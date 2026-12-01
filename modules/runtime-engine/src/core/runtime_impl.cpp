#include "core/runtime_impl.hpp"
#include "utils/file_utils.hpp"

#include <future>
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::engine {

namespace {

std::string resolve_session_id(const LlmConfig& config,
                               const GenerationRequest& request,
                               const EngineConfig& engine_cfg) {
    if (!request.session_id.empty()) return request.session_id;
    if (!config.session_id.empty()) return config.session_id;
    if (!engine_cfg.session.default_session_id.empty()) return engine_cfg.session.default_session_id;
    return "default";
}

bool is_any_aborted(const GenerationRequest& req,
                    const std::shared_ptr<std::atomic<bool>>& internal_abort) {
    return (req.abort_signal && req.abort_signal->load(std::memory_order_relaxed)) ||
           (internal_abort && internal_abort->load(std::memory_order_relaxed));
}

bool is_any_aborted(const SttRequest& req,
                    const std::shared_ptr<std::atomic<bool>>& internal_abort) {
    return (req.abort_signal && req.abort_signal->load(std::memory_order_relaxed)) ||
           (internal_abort && internal_abort->load(std::memory_order_relaxed));
}

bool is_any_aborted(const TtsRequest& req,
                    const std::shared_ptr<std::atomic<bool>>& internal_abort) {
    return (req.abort_signal && req.abort_signal->load(std::memory_order_relaxed)) ||
           (internal_abort && internal_abort->load(std::memory_order_relaxed));
}

Result<GenerationResult> make_cancelled_result() {
    GenerationResult res;
    res.finish_reason = FinishReason::Cancelled;
    res.success = true;
    return Result<GenerationResult>::success(std::move(res));
}

// Hash deterministik untuk mengelompokkan item dengan Model + Context identik.
std::string make_model_context_signature(const LlmConfig& cfg) {
    const auto& m = cfg.model;
    const auto& c = cfg.context;
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << m.path << '|' << m.check_tensors << '|' << m.use_extra_bufts << '|'
        << m.vocab_only << '|' << m.no_host << '|' << m.no_alloc << '|' << m.load_mtp << '|'
        << c.n_ctx << '|' << c.n_batch << '|' << c.n_ubatch << '|'
        << c.n_threads << '|' << c.n_threads_batch << '|' << c.embeddings << '|'
        << c.offload_kqv << '|' << c.op_offload << '|' << c.swa_full << '|'
        << c.kv_unified << '|' << c.flash_attn << '|' << c.pooling << '|'
        << c.type_k << '|' << c.type_v << '|' << c.ctx_type << '|'
        << c.rope_scaling_type << '|' << c.attention_type << '|'
        << c.rope_freq_base << '|' << c.rope_freq_scale << '|'
        << c.yarn_ext_factor << '|' << c.yarn_attn_factor << '|'
        << c.yarn_beta_fast << '|' << c.yarn_beta_slow << '|' << c.yarn_orig_ctx << '|'
        << c.n_seq_max << '|' << c.n_rs_seq << '|' << c.moe_cache_size;
    return oss.str();
}

std::string fnv1a_hex(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << h;
    return out.str();
}

} // anonymous namespace

RuntimeImpl::RuntimeImpl() {
    backend_registry_.register_builtin_providers();
}

RuntimeImpl::~RuntimeImpl() {
    shutdown();
}

std::shared_ptr<RuntimeImpl::JobGuard> RuntimeImpl::try_begin_job() {
    std::lock_guard<std::mutex> lock(shutdown_mutex_);
    if (is_shutdown_.load(std::memory_order_acquire)) {
        return nullptr;
    }
    ++active_jobs_count_;
    return std::make_shared<JobGuard>(this);
}

void RuntimeImpl::end_job() {
    std::lock_guard<std::mutex> lock(shutdown_mutex_);
    if (active_jobs_count_ > 0) {
        --active_jobs_count_;
    }
    if (active_jobs_count_ == 0) {
        in_flight_cv_.notify_all();
    }
}

EngineConfig RuntimeImpl::get_engine_config() const {
    std::shared_lock<std::shared_mutex> lock(config_mutex_);
    return engine_config_;
}

void RuntimeImpl::register_abort_signal(const std::shared_ptr<std::atomic<bool>>& signal) {
    if (!signal) return;
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    if (jobs_aborted_ || is_shutdown_.load(std::memory_order_acquire)) {
        signal->store(true, std::memory_order_relaxed);
        return;
    }
    active_abort_signals_.erase(
        std::remove_if(active_abort_signals_.begin(), active_abort_signals_.end(),
            [](const std::weak_ptr<std::atomic<bool>>& wp) { return wp.expired(); }),
        active_abort_signals_.end()
    );
    active_abort_signals_.push_back(signal);
}

void RuntimeImpl::abort_all_active_jobs() {
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    jobs_aborted_ = true;
    for (auto& wp : active_abort_signals_) {
        if (auto sp = wp.lock()) {
            sp->store(true, std::memory_order_relaxed);
        }
    }
    active_abort_signals_.clear();
}

void RuntimeImpl::configure_engine(const std::string& engine_config_path) {
    auto config = load_engine_config(engine_config_path);
    configure_engine(config);
}

void RuntimeImpl::configure_engine(const EngineConfig& config) {
    auto job_guard = try_begin_job();
    if (!job_guard) return;

    {
        std::unique_lock<std::shared_mutex> lock(config_mutex_);
        engine_config_ = config;
    }

    execution_controller_.update_config(config);
    model_gate_.update_config(config);
    backend_registry_.update_config(config);
    // Inisialisasi provider bawaan lebih awal agar backend siap setelah configure_engine(),
    // sesuai kontrak lama Runtime (BackendManager aktif setelah configure).
    (void)backend_registry_.resolve(ModelModality::Llm, "", config);
}

void RuntimeImpl::preload(const std::vector<std::string>& config_paths) {
    auto job_guard = try_begin_job();
    if (!job_guard || config_paths.empty()) return;

    const auto engine_cfg = get_engine_config();

    std::vector<std::string> allowed_paths;
    std::unordered_set<std::string> planned_models;
    for (const auto& p : config_paths) {
        std::string mpath;
        try {
            const auto t = utils::detect_config_type(p);
            if (t == utils::ConfigType::Llm) {
                mpath = load_llm_config(p).model.path;
            } else if (t == utils::ConfigType::Embedding) {
                mpath = load_embedding_config(p).model.path;
            } else {
                continue;
            }
        } catch (...) {
            continue;
        }

        const std::string mkey = utils::canonical_model_key(mpath);
        if (engine_cfg.max_loaded_models > 0 &&
            planned_models.count(mkey) == 0 &&
            planned_models.size() >= engine_cfg.max_loaded_models) {
            continue; // Lewati; model akan dimuat lazy saat dipanggil.
        }
        planned_models.insert(mkey);
        allowed_paths.push_back(p);
    }

    switch (engine_cfg.load_strategy) {
        case LoadStrategy::Lazy:
            break;
        case LoadStrategy::Sequential:
            for (const auto& p : allowed_paths) {
                if (is_shutdown_.load(std::memory_order_acquire)) break;
                const auto t = utils::detect_config_type(p);
                const auto modality = (t == utils::ConfigType::Embedding)
                    ? ModelModality::Embedding : ModelModality::Llm;
                auto pr = backend_registry_.resolve(modality, "", engine_cfg);
                if (!pr) continue;
                if (modality == ModelModality::Embedding) {
                    if (pr.value->embedding()) pr.value->embedding()->preload(p, engine_cfg);
                } else if (pr.value->llm()) {
                    pr.value->llm()->preload(p, engine_cfg);
                }
            }
            break;
        case LoadStrategy::Parallel: {
            std::vector<std::future<void>> futs;
            for (const auto& p : allowed_paths) {
                futs.push_back(std::async(std::launch::async, [this, p, engine_cfg]() {
                    if (is_shutdown_.load(std::memory_order_acquire)) return;
                    const auto t = utils::detect_config_type(p);
                    const auto modality = (t == utils::ConfigType::Embedding)
                        ? ModelModality::Embedding : ModelModality::Llm;
                    auto pr = backend_registry_.resolve(modality, "", engine_cfg);
                    if (!pr) return;
                    if (modality == ModelModality::Embedding) {
                        if (pr.value->embedding()) pr.value->embedding()->preload(p, engine_cfg);
                    } else if (pr.value->llm()) {
                        pr.value->llm()->preload(p, engine_cfg);
                    }
                }));
            }
            std::exception_ptr first_err;
            for (auto& f : futs) {
                try {
                    f.get();
                } catch (...) {
                    if (!first_err) first_err = std::current_exception();
                }
            }
            if (first_err) std::rethrow_exception(first_err);
            break;
        }
    }
}

Result<GenerationResult> RuntimeImpl::generate(const std::string& config_path,
                                               const GenerationRequest& request,
                                               bool stream,
                                               bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }

    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return generate_impl(config_path, request, stream, collect_metrics, internal_abort);
}

Result<GenerationResult> RuntimeImpl::generate(const LlmConfig& config,
                                               const GenerationRequest& request,
                                               bool stream,
                                               bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }

    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return generate_impl(config, request, stream, collect_metrics, internal_abort);
}

Result<GenerationResult> RuntimeImpl::generate_impl(
    const std::string& config_path,
    const GenerationRequest& request,
    bool stream,
    bool collect_metrics,
    const std::shared_ptr<std::atomic<bool>>& internal_abort) {

    if (is_shutdown_.load(std::memory_order_acquire)) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (!request.valid()) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig, "Request tidak valid");
    }
    if (is_any_aborted(request, internal_abort)) {
        return make_cancelled_result();
    }

    const auto engine_cfg = get_engine_config();

    LlmConfig loaded_cfg;
    try {
        loaded_cfg = load_llm_config(config_path);
    } catch (const std::exception& e) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }

    auto pr = backend_registry_.resolve(ModelModality::Llm, loaded_cfg.backend, engine_cfg);
    if (!pr) return Result<GenerationResult>::error(pr.status, pr.error_message);
    auto* ll = pr.value->llm();
    if (!ll) {
        return Result<GenerationResult>::error(OperationStatus::ErrorUnsupportedModality,
                                               "Backend tidak menyediakan antarmuka LLM");
    }
    const std::string model_key = utils::canonical_model_key(loaded_cfg.model.path);

    // 1. Reservasi slot model unik sebelum mengambil slot eksekusi.
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mstatus = model_gate_.acquire(
            model_key, loaded_cfg.pin_in_memory, model_guard, &gate_err,
            request.abort_signal ? request.abort_signal.get() : nullptr,
            internal_abort ? internal_abort.get() : nullptr);
        if (is_shutdown_.load(std::memory_order_acquire) || mstatus == OperationStatus::ErrorShutdown) {
            return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
        }
        if (mstatus != OperationStatus::Success) {
            if (is_any_aborted(request, internal_abort)) return make_cancelled_result();
            return Result<GenerationResult>::error(mstatus, gate_err);
        }
    }

    // 2. Global LRU eviction lintas backend sebelum model baru dimuat.
    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    // 3. Baru ambil slot ExecutionController.
    std::unique_ptr<ExecutionController::Guard> execution_slot;
    const auto slot_status = execution_controller_.acquire_slot(
        execution_slot,
        request.abort_signal ? request.abort_signal.get() : nullptr,
        internal_abort ? internal_abort.get() : nullptr);

    if (is_shutdown_.load(std::memory_order_acquire) || slot_status == OperationStatus::ErrorShutdown) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (slot_status != OperationStatus::Success) {
        if (is_any_aborted(request, internal_abort)) {
            return make_cancelled_result();
        }
        std::string err_msg = (slot_status == OperationStatus::ErrorBusy)
            ? "Antrean penuh, server sibuk"
            : "Waktu tunggu antrean habis (timeout)";
        return Result<GenerationResult>::error(slot_status, err_msg);
    }

    std::string session_id = request.session_id;
    if (session_id.empty()) {
        session_id = loaded_cfg.session_id;
        if (session_id.empty()) session_id = engine_cfg.session.default_session_id;
        if (session_id.empty()) session_id = "default";
    }

    return ll->generate(config_path, session_id, request, engine_cfg, stream, collect_metrics,
                        internal_abort ? internal_abort.get() : nullptr);
}

Result<GenerationResult> RuntimeImpl::generate_impl(
    const LlmConfig& config,
    const GenerationRequest& request,
    bool stream,
    bool collect_metrics,
    const std::shared_ptr<std::atomic<bool>>& internal_abort) {

    if (is_shutdown_.load(std::memory_order_acquire)) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (!request.valid()) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig, "Request tidak valid");
    }
    if (is_any_aborted(request, internal_abort)) {
        return make_cancelled_result();
    }

    const auto engine_cfg = get_engine_config();
    auto pr = backend_registry_.resolve(ModelModality::Llm, config.backend, engine_cfg);
    if (!pr) return Result<GenerationResult>::error(pr.status, pr.error_message);
    auto* ll = pr.value->llm();
    if (!ll) {
        return Result<GenerationResult>::error(OperationStatus::ErrorUnsupportedModality,
                                               "Backend tidak menyediakan antarmuka LLM");
    }
    const std::string model_key = utils::canonical_model_key(config.model.path);

    // 1. Reservasi slot model unik sebelum ExecutionController.
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mstatus = model_gate_.acquire(
            model_key, config.pin_in_memory, model_guard, &gate_err,
            request.abort_signal ? request.abort_signal.get() : nullptr,
            internal_abort ? internal_abort.get() : nullptr);
        if (is_shutdown_.load(std::memory_order_acquire) || mstatus == OperationStatus::ErrorShutdown) {
            return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
        }
        if (mstatus != OperationStatus::Success) {
            if (is_any_aborted(request, internal_abort)) return make_cancelled_result();
            return Result<GenerationResult>::error(mstatus, gate_err);
        }
    }

    // 2. Global LRU eviction lintas backend sebelum load model baru.
    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    // 3. Slot eksekusi, lalu eksekusi melalui capability interface.
    std::unique_ptr<ExecutionController::Guard> execution_slot;
    const auto slot_status = execution_controller_.acquire_slot(
        execution_slot,
        request.abort_signal ? request.abort_signal.get() : nullptr,
        internal_abort ? internal_abort.get() : nullptr);

    if (is_shutdown_.load(std::memory_order_acquire) || slot_status == OperationStatus::ErrorShutdown) {
        return Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (slot_status != OperationStatus::Success) {
        if (is_any_aborted(request, internal_abort)) {
            return make_cancelled_result();
        }
        std::string err_msg = (slot_status == OperationStatus::ErrorBusy)
            ? "Antrean penuh, server sibuk"
            : "Waktu tunggu antrean habis (timeout)";
        return Result<GenerationResult>::error(slot_status, err_msg);
    }

    const std::string session_id = resolve_session_id(config, request, engine_cfg);
    return ll->generate(config, session_id, request, engine_cfg, stream, collect_metrics,
                        internal_abort ? internal_abort.get() : nullptr);
}

GenerationHandle RuntimeImpl::generate_async(const std::string& config_path,
                                             GenerationRequest request,
                                             bool stream,
                                             bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        std::promise<Result<GenerationResult>> prom;
        prom.set_value(Result<GenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime telah di-shutdown"));
        return GenerationHandle(prom.get_future(), nullptr);
    }

    // Tidak menimpa request.abort_signal milik pemanggil; buat sinyal khusus handle.
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);

    auto future = std::async(std::launch::async,
        [this, job_guard = std::move(job_guard), internal_abort,
         config_path, req = std::move(request), stream, collect_metrics]() mutable {
            struct GuardRelease {
                std::shared_ptr<JobGuard>& g;
                ~GuardRelease() { g.reset(); }
            } release_on_exit{job_guard};

            return this->generate_impl(config_path, req, stream, collect_metrics, internal_abort);
        }
    );

    return GenerationHandle(std::move(future), internal_abort);
}

GenerationHandle RuntimeImpl::generate_async(const LlmConfig& config,
                                             GenerationRequest request,
                                             bool stream,
                                             bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        std::promise<Result<GenerationResult>> prom;
        prom.set_value(Result<GenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime telah di-shutdown"));
        return GenerationHandle(prom.get_future(), nullptr);
    }

    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);

    auto future = std::async(std::launch::async,
        [this, job_guard = std::move(job_guard), internal_abort,
         cfg = config, req = std::move(request), stream, collect_metrics]() mutable {
            struct GuardRelease {
                std::shared_ptr<JobGuard>& g;
                ~GuardRelease() { g.reset(); }
            } release_on_exit{job_guard};

            return this->generate_impl(cfg, req, stream, collect_metrics, internal_abort);
        }
    );

    return GenerationHandle(std::move(future), internal_abort);
}

Result<EmbeddingResult> RuntimeImpl::embed(const std::string& config_path,
                                           const EmbeddingRequest& request) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }

    const auto engine_cfg = get_engine_config();
    EmbeddingConfig loaded_cfg;
    try {
        loaded_cfg = load_embedding_config(config_path);
    } catch (const std::exception& e) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }
    auto pr = backend_registry_.resolve(ModelModality::Embedding, loaded_cfg.backend, engine_cfg);
    if (!pr) return Result<EmbeddingResult>::error(pr.status, pr.error_message);
    auto* emb = pr.value->embedding();
    if (!emb) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorUnsupportedModality,
                                              "Backend tidak menyediakan antarmuka embedding");
    }

    const std::string model_key = utils::canonical_model_key(loaded_cfg.model.path);
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mstatus = model_gate_.acquire(
            model_key, loaded_cfg.pin_in_memory, model_guard, &gate_err);
        if (is_shutdown_.load(std::memory_order_acquire) || mstatus == OperationStatus::ErrorShutdown) {
            return Result<EmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
        }
        if (mstatus != OperationStatus::Success) {
            return Result<EmbeddingResult>::error(mstatus, gate_err);
        }
    }
    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    std::unique_ptr<ExecutionController::Guard> execution_slot;
    const auto slot_status = execution_controller_.acquire_slot(execution_slot);
    if (is_shutdown_.load(std::memory_order_acquire) || slot_status == OperationStatus::ErrorShutdown) {
        return Result<EmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (slot_status != OperationStatus::Success) {
        std::string err_msg = (slot_status == OperationStatus::ErrorBusy)
            ? "Antrean penuh, server sibuk"
            : "Waktu tunggu antrean habis (timeout)";
        return Result<EmbeddingResult>::error(slot_status, err_msg);
    }

    return emb->embed(config_path, request, engine_cfg);
}

Result<BatchEmbeddingResult> RuntimeImpl::embed_batch(const std::string& config_path,
                                                      const BatchEmbeddingRequest& request) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }

    const auto engine_cfg = get_engine_config();
    EmbeddingConfig loaded_cfg;
    try {
        loaded_cfg = load_embedding_config(config_path);
    } catch (const std::exception& e) {
        return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }
    auto pr = backend_registry_.resolve(ModelModality::Embedding, loaded_cfg.backend, engine_cfg);
    if (!pr) return Result<BatchEmbeddingResult>::error(pr.status, pr.error_message);
    auto* emb = pr.value->embedding();
    if (!emb) {
        return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorUnsupportedModality,
                                                   "Backend tidak menyediakan antarmuka embedding");
    }

    const std::string model_key = utils::canonical_model_key(loaded_cfg.model.path);
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mstatus = model_gate_.acquire(
            model_key, loaded_cfg.pin_in_memory, model_guard, &gate_err);
        if (is_shutdown_.load(std::memory_order_acquire) || mstatus == OperationStatus::ErrorShutdown) {
            return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
        }
        if (mstatus != OperationStatus::Success) {
            return Result<BatchEmbeddingResult>::error(mstatus, gate_err);
        }
    }
    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    std::unique_ptr<ExecutionController::Guard> execution_slot;
    const auto slot_status = execution_controller_.acquire_slot(execution_slot);
    if (is_shutdown_.load(std::memory_order_acquire) || slot_status == OperationStatus::ErrorShutdown) {
        return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (slot_status != OperationStatus::Success) {
        std::string err_msg = (slot_status == OperationStatus::ErrorBusy)
            ? "Antrean penuh, server sibuk"
            : "Waktu tunggu antrean habis (timeout)";
        return Result<BatchEmbeddingResult>::error(slot_status, err_msg);
    }

    return emb->embed_batch(config_path, request, engine_cfg);
}

// ============================================================================
// BATCH GENERATION — Mode A (Multi-Context) & Mode B (Multi-Sequence)
// ============================================================================

Result<BatchGenerationResult> RuntimeImpl::generate_batch(
        const BatchGenerationRequest& request,
        bool stream,
        bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<BatchGenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    auto batch_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(batch_abort);
    return generate_batch_impl(request, stream, collect_metrics, batch_abort);
}

BatchGenerationHandle RuntimeImpl::generate_batch_async(
        BatchGenerationRequest request,
        bool stream,
        bool collect_metrics) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        std::promise<Result<BatchGenerationResult>> prom;
        prom.set_value(Result<BatchGenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime telah di-shutdown"));
        return BatchGenerationHandle(prom.get_future(), nullptr);
    }

    auto batch_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(batch_abort);

    auto future = std::async(std::launch::async,
        [this, job_guard = std::move(job_guard), batch_abort,
         req = std::move(request), stream, collect_metrics]() mutable {
            struct GuardRelease {
                std::shared_ptr<JobGuard>& g;
                ~GuardRelease() { g.reset(); }
            } release_on_exit{job_guard};
            return this->generate_batch_impl(req, stream, collect_metrics, batch_abort);
        });

    return BatchGenerationHandle(std::move(future), batch_abort);
}

Result<BatchGenerationResult> RuntimeImpl::generate_batch_impl(
        const BatchGenerationRequest& request,
        bool stream,
        bool collect_metrics,
        const std::shared_ptr<std::atomic<bool>>& batch_abort) {

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();

    if (is_shutdown_.load(std::memory_order_acquire)) {
        return Result<BatchGenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (!request.valid()) {
        return Result<BatchGenerationResult>::error(
            OperationStatus::ErrorInvalidConfig, "BatchGenerationRequest tidak boleh kosong");
    }

    const auto engine_cfg = get_engine_config();
    BatchGenerationResult batch_res;
    batch_res.items.resize(request.items.size());
    for (size_t i = 0; i < request.items.size(); ++i) {
        batch_res.items[i].input_index = i;
    }

    // =========================================================================
    // TAHAP 1: Resolve config tiap item & bentuk ExecutionGroup otomatis
    // =========================================================================
    struct ExecutionGroup {
        bool is_multi_seq = false;
        LlmConfig base_config;
        std::string config_path;
        std::string session_id;
        std::string backend_name = "auto";
        std::vector<MultiSeqSlotInput> slots;
    };

    std::vector<ExecutionGroup> groups;
    std::unordered_map<std::string, size_t> mseq_group_index;

    for (size_t i = 0; i < request.items.size(); ++i) {
        const auto& raw = request.items[i];

        if (!raw.request.valid()) {
            batch_res.items[i].status = OperationStatus::ErrorInvalidConfig;
            batch_res.items[i].error_message = "GenerationRequest tidak valid (prompt/messages kosong)";
            if (request.fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            continue;
        }

        LlmConfig resolved_cfg;
        try {
            if (raw.llm_config.has_value()) {
                resolved_cfg = *raw.llm_config;
            } else if (!raw.config_path.empty()) {
                resolved_cfg = load_llm_config(raw.config_path);
            } else {
                batch_res.items[i].status = OperationStatus::ErrorInvalidConfig;
                batch_res.items[i].error_message =
                    "BatchGenerationItem wajib mengisi config_path atau llm_config";
                if (request.fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
                continue;
            }
        } catch (const std::exception& e) {
            batch_res.items[i].status = OperationStatus::ErrorInvalidConfig;
            batch_res.items[i].error_message = e.what();
            if (request.fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            continue;
        }

        // Item stateful (KV reuse / anchor_turn / persistent_cache) tidak boleh
        // digabung: ia perlu sesi & KV-cache sendiri.
        const bool wants_stateful_kv =
            !raw.request.reset_generate || raw.request.anchor_turn > 0 || resolved_cfg.persistent_cache;
        const bool eligible_multi_seq = request.auto_multi_sequence && !wants_stateful_kv;

        if (eligible_multi_seq) {
            const std::string sig = resolved_cfg.backend + "|" +
                                    make_model_context_signature(resolved_cfg);
            auto it = mseq_group_index.find(sig);
            if (it == mseq_group_index.end()) {
                ExecutionGroup g;
                g.base_config = resolved_cfg;
                g.config_path = raw.config_path;
                g.session_id  = "__batch_ctx_" + fnv1a_hex(sig);
                g.backend_name = resolved_cfg.backend;
                g.slots.push_back({i, std::move(resolved_cfg), &raw.request});
                mseq_group_index[sig] = groups.size();
                groups.push_back(std::move(g));
            } else {
                groups[it->second].slots.push_back({i, std::move(resolved_cfg), &raw.request});
            }
        } else {
            ExecutionGroup g;
            g.is_multi_seq = false;
            g.base_config  = resolved_cfg;
            g.config_path  = raw.config_path;
            g.session_id   = resolve_session_id(resolved_cfg, raw.request, engine_cfg);
            g.backend_name = resolved_cfg.backend;
            g.slots.push_back({i, std::move(resolved_cfg), &raw.request});
            groups.push_back(std::move(g));
        }
    }

    // Hanya grup dengan >1 slot yang benar-benar memakai continuous batching.
    size_t multi_seq_groups = 0;
    for (auto& g : groups) {
        if (g.slots.size() <= 1) continue;
        g.is_multi_seq = true;
        ++multi_seq_groups;
        if (g.base_config.context.n_seq_max <= 1) {
            const uint32_t cap = request.default_max_seq_per_context > 0
                ? request.default_max_seq_per_context : 8u;
            g.base_config.context.n_seq_max = std::min<uint32_t>(
                static_cast<uint32_t>(g.slots.size()), std::max<uint32_t>(2u, cap));
        }
        // Hindari bentrok dengan sesi lain yang memakai signature sama tapi n_seq_max beda.
        g.session_id += "_s" + std::to_string(g.base_config.context.n_seq_max);
    }

    batch_res.execution_groups_count = groups.size();
    batch_res.multi_seq_groups_count = multi_seq_groups;

    // =========================================================================
    // TAHAP 2: Model-Bucket Wave Scheduling (1 bucket = 1 model residency)
    // =========================================================================
    auto run_group = [&](ExecutionGroup& g) {
        if (!g.is_multi_seq) {
            // Jalur single-sequence standar: KV reuse & persistent cache penuh terjaga.
            const auto& slot = g.slots[0];
            GenerationRequest req_copy = *slot.request;
            if (req_copy.session_id.empty()) req_copy.session_id = g.session_id;
            auto r = generate_impl(slot.item_config, req_copy, stream, collect_metrics, batch_abort);

            auto& dst = batch_res.items[slot.input_index];
            dst.status        = r.status;
            dst.generation    = std::move(r.value);
            dst.error_message = std::move(r.error_message);
            if (request.fail_fast && !dst.ok() && batch_abort) {
                batch_abort->store(true, std::memory_order_relaxed);
            }
            return;
        }

        if (is_shutdown_.load(std::memory_order_acquire)) {
            for (const auto& s : g.slots) {
                batch_res.items[s.input_index].status = OperationStatus::ErrorShutdown;
                batch_res.items[s.input_index].error_message = "Runtime telah di-shutdown";
            }
            return;
        }
        if (batch_abort && batch_abort->load(std::memory_order_relaxed)) {
            for (const auto& s : g.slots) {
                batch_res.items[s.input_index].status = OperationStatus::Success;
                batch_res.items[s.input_index].generation.finish_reason = FinishReason::Cancelled;
                batch_res.items[s.input_index].generation.success = true;
            }
            return;
        }

        // Satu ExecutionController slot + satu SessionLease untuk seluruh grup.
        std::unique_ptr<ExecutionController::Guard> slot_guard;
        const auto slot_status = execution_controller_.acquire_slot(
            slot_guard, nullptr, batch_abort ? batch_abort.get() : nullptr);
        if (is_shutdown_.load(std::memory_order_acquire) ||
            slot_status == OperationStatus::ErrorShutdown) {
            for (const auto& s : g.slots) {
                batch_res.items[s.input_index].status = OperationStatus::ErrorShutdown;
                batch_res.items[s.input_index].error_message = "Runtime telah di-shutdown";
            }
            return;
        }
        if (slot_status != OperationStatus::Success) {
            const bool cancelled = batch_abort && batch_abort->load(std::memory_order_relaxed);
            for (const auto& s : g.slots) {
                if (cancelled) {
                    batch_res.items[s.input_index].status = OperationStatus::Success;
                    batch_res.items[s.input_index].generation.finish_reason = FinishReason::Cancelled;
                    batch_res.items[s.input_index].generation.success = true;
                } else {
                    batch_res.items[s.input_index].status = slot_status;
                    batch_res.items[s.input_index].error_message =
                        (slot_status == OperationStatus::ErrorBusy)
                            ? "Antrean penuh, server sibuk"
                            : "Waktu tunggu antrean habis (timeout)";
                }
            }
            return;
        }

        auto pr = backend_registry_.resolve(ModelModality::Llm, g.backend_name, engine_cfg);
        if (!pr) {
            for (const auto& s : g.slots) {
                batch_res.items[s.input_index].status = pr.status;
                batch_res.items[s.input_index].error_message = pr.error_message;
            }
            return;
        }
        auto* ll = pr.value->llm();
        if (!ll) {
            for (const auto& s : g.slots) {
                batch_res.items[s.input_index].status = OperationStatus::ErrorUnsupportedModality;
                batch_res.items[s.input_index].error_message = "Backend tidak menyediakan antarmuka LLM";
            }
            return;
        }
        ll->generate_multi_sequence(
            g.base_config, g.session_id, g.slots, engine_cfg, stream, collect_metrics,
            request.fail_fast, batch_res.items, batch_abort,
            batch_abort ? batch_abort.get() : nullptr);
    };

    // Kumpulkan semua grup (multi-seq & dedicated) yang memakai model sama.
    struct ModelBucket {
        std::string model_key;
        std::string backend_name = "auto";
        bool pin_in_memory = false;
        std::vector<size_t> group_indices;
    };
    std::vector<ModelBucket> buckets;
    std::unordered_map<std::string, size_t> bucket_map;
    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& g = groups[gi];
        const std::string bkey = g.backend_name + "|" +
                                 utils::canonical_model_key(g.base_config.model.path);
        auto it = bucket_map.find(bkey);
        if (it == bucket_map.end()) {
            bucket_map[bkey] = buckets.size();
            buckets.push_back({utils::canonical_model_key(g.base_config.model.path),
                               g.backend_name, g.base_config.pin_in_memory, {gi}});
        } else {
            buckets[it->second].group_indices.push_back(gi);
            buckets[it->second].pin_in_memory =
                buckets[it->second].pin_in_memory || g.base_config.pin_in_memory;
        }
    }

    size_t max_model_workers = buckets.size();
    if (engine_cfg.max_loaded_models > 0) {
        max_model_workers = std::min<size_t>(max_model_workers, engine_cfg.max_loaded_models);
    }
    if (engine_cfg.execution_mode == ExecutionMode::Sequential) {
        max_model_workers = 1;
    } else if (engine_cfg.execution_mode == ExecutionMode::Pooled) {
        const size_t pool = engine_cfg.max_concurrency > 0
            ? engine_cfg.max_concurrency
            : std::max<size_t>(1, std::thread::hardware_concurrency());
        max_model_workers = std::min(max_model_workers, pool);
    }
    if (request.max_parallel_groups > 0) {
        max_model_workers = std::min(max_model_workers, request.max_parallel_groups);
    }
    max_model_workers = std::max<size_t>(1, max_model_workers);

    auto fail_bucket = [&](const ModelBucket& b, OperationStatus st, const std::string& msg) {
        for (size_t gi : b.group_indices) {
            for (const auto& s : groups[gi].slots) {
                auto& dst = batch_res.items[s.input_index];
                dst.status = st;
                dst.error_message = msg;
                if (st == OperationStatus::Success) {
                    dst.generation.finish_reason = FinishReason::Cancelled;
                    dst.generation.success = true;
                }
            }
        }
    };

    auto run_model_bucket = [&](const ModelBucket& bucket) {
        if (is_shutdown_.load(std::memory_order_acquire)) {
            fail_bucket(bucket, OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
            return;
        }
        if (batch_abort && batch_abort->load(std::memory_order_relaxed)) {
            fail_bucket(bucket, OperationStatus::Success, "");
            return;
        }

        // Satu Guard untuk seluruh bucket: model tetap resident hingga semua grup selesai.
        auto pr = backend_registry_.resolve(ModelModality::Llm, bucket.backend_name, engine_cfg);
        if (!pr) {
            fail_bucket(bucket, pr.status, pr.error_message);
            return;
        }
        if (!pr.value->llm()) {
            fail_bucket(bucket, OperationStatus::ErrorUnsupportedModality,
                        "Backend tidak menyediakan antarmuka LLM");
            return;
        }

        std::unique_ptr<ModelResidencyGate::Guard> model_guard;
        std::string gate_err;
        if (!bucket.model_key.empty()) {
            const auto mstatus = model_gate_.acquire(
                bucket.model_key, bucket.pin_in_memory, model_guard, &gate_err,
                nullptr, batch_abort ? batch_abort.get() : nullptr);
            if (is_shutdown_.load(std::memory_order_acquire) ||
                mstatus == OperationStatus::ErrorShutdown) {
                fail_bucket(bucket, OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
                return;
            }
            if (mstatus != OperationStatus::Success) {
                if (batch_abort && batch_abort->load(std::memory_order_relaxed)) {
                    fail_bucket(bucket, OperationStatus::Success, "");
                } else {
                    fail_bucket(bucket, mstatus, gate_err);
                }
                return;
            }
        }

        backend_registry_.enforce_model_quota(
            model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

        for (size_t gi : bucket.group_indices) run_group(groups[gi]);
        // SessionLease di run_group hancur lebih dulu; baru model_guard melepas kuota.
    };

    std::atomic<size_t> next_bucket{0};
    if (!buckets.empty()) {
        if (max_model_workers == 1) {
            for (const auto& b : buckets) run_model_bucket(b);
        } else {
            std::vector<std::thread> workers;
            workers.reserve(max_model_workers);
            for (size_t w = 0; w < max_model_workers; ++w) {
                workers.emplace_back([&]() {
                    while (true) {
                        const size_t bi = next_bucket.fetch_add(1, std::memory_order_relaxed);
                        if (bi >= buckets.size()) break;
                        run_model_bucket(buckets[bi]);
                    }
                });
            }
            for (auto& t : workers) t.join();
        }
    }

    batch_res.total_elapsed_ms = std::chrono::duration<double, std::milli>(
        Clock::now() - t0).count();
    return Result<BatchGenerationResult>::success(std::move(batch_res));
}

Result<BatchGenerationResult> RuntimeImpl::generate_batch(
        const std::string& config_path,
        const std::vector<GenerationRequest>& requests,
        bool stream,
        bool collect_metrics) {
    BatchGenerationRequest batch;
    batch.items.reserve(requests.size());
    for (const auto& req : requests) {
        BatchGenerationItem item;
        item.config_path = config_path;
        item.request = req;
        batch.items.push_back(std::move(item));
    }
    return generate_batch(batch, stream, collect_metrics);
}

Result<BatchGenerationResult> RuntimeImpl::generate_batch(
        const LlmConfig& config,
        const std::vector<GenerationRequest>& requests,
        bool stream,
        bool collect_metrics) {
    BatchGenerationRequest batch;
    batch.items.reserve(requests.size());
    for (const auto& req : requests) {
        BatchGenerationItem item;
        item.llm_config = config;
        item.request = req;
        batch.items.push_back(std::move(item));
    }
    return generate_batch(batch, stream, collect_metrics);
}

Result<SttResult> RuntimeImpl::transcribe_impl(
    const SttConfig& config,
    const std::string& config_path,
    const SttRequest& request,
    const std::shared_ptr<std::atomic<bool>>& internal_abort) {

    if (is_shutdown_.load(std::memory_order_acquire)) {
        return Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (!request.valid()) {
        return Result<SttResult>::error(OperationStatus::ErrorInvalidInput,
                                        "SttRequest membutuhkan audio PCM atau wav_path");
    }

    const auto engine_cfg = get_engine_config();
    auto prov_res = backend_registry_.resolve(ModelModality::Stt, config.backend, engine_cfg);
    if (!prov_res) return Result<SttResult>::error(prov_res.status, prov_res.error_message);
    auto* stt = prov_res.value->stt();
    if (!stt) {
        return Result<SttResult>::error(OperationStatus::ErrorUnsupportedModality,
                                        "Backend tidak menyediakan antarmuka STT");
    }

    const std::string raw_key = !config.model.model_dir.empty()
        ? config.model.model_dir : config.model.encoder_path;
    const std::string model_key = utils::canonical_model_key(raw_key);

    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mst = model_gate_.acquire(
            model_key, config.pin_in_memory, model_guard, &gate_err,
            request.abort_signal ? request.abort_signal.get() : nullptr,
            internal_abort ? internal_abort.get() : nullptr);
        if (mst != OperationStatus::Success) {
            if (is_any_aborted(request, internal_abort)) {
                SttResult cancelled;
                cancelled.cancelled = true;
                return Result<SttResult>::success(std::move(cancelled));
            }
            return Result<SttResult>::error(mst, gate_err);
        }
    }

    std::unique_ptr<ExecutionController::Guard> exec_slot;
    const auto est = execution_controller_.acquire_slot(
        exec_slot,
        request.abort_signal ? request.abort_signal.get() : nullptr,
        internal_abort ? internal_abort.get() : nullptr);
    if (est != OperationStatus::Success) {
        return Result<SttResult>::error(est, "Gagal memperoleh slot eksekusi STT");
    }

    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    const std::atomic<bool>* abort_ptr = internal_abort ? internal_abort.get() : nullptr;
    return config_path.empty()
        ? stt->transcribe(config, request, engine_cfg, abort_ptr)
        : stt->transcribe(config_path, request, engine_cfg, abort_ptr);
}

Result<TtsResult> RuntimeImpl::synthesize_impl(
    const TtsConfig& config,
    const std::string& config_path,
    const TtsRequest& request,
    bool stream,
    const std::shared_ptr<std::atomic<bool>>& internal_abort) {

    if (is_shutdown_.load(std::memory_order_acquire)) {
        return Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    if (!request.valid()) {
        return Result<TtsResult>::error(OperationStatus::ErrorInvalidInput, "TtsRequest membutuhkan teks");
    }

    const auto engine_cfg = get_engine_config();
    auto prov_res = backend_registry_.resolve(ModelModality::Tts, config.backend, engine_cfg);
    if (!prov_res) return Result<TtsResult>::error(prov_res.status, prov_res.error_message);
    auto* tts = prov_res.value->tts();
    if (!tts) {
        return Result<TtsResult>::error(OperationStatus::ErrorUnsupportedModality,
                                        "Backend tidak menyediakan antarmuka TTS");
    }

    const std::string model_key = utils::canonical_model_key(config.model.model_path);
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    std::string gate_err;
    if (!model_key.empty()) {
        const auto mst = model_gate_.acquire(
            model_key, config.pin_in_memory, model_guard, &gate_err,
            request.abort_signal ? request.abort_signal.get() : nullptr,
            internal_abort ? internal_abort.get() : nullptr);
        if (mst != OperationStatus::Success) {
            if (is_any_aborted(request, internal_abort)) {
                TtsResult cancelled;
                cancelled.cancelled = true;
                return Result<TtsResult>::success(std::move(cancelled));
            }
            return Result<TtsResult>::error(mst, gate_err);
        }
    }

    std::unique_ptr<ExecutionController::Guard> exec_slot;
    const auto est = execution_controller_.acquire_slot(
        exec_slot,
        request.abort_signal ? request.abort_signal.get() : nullptr,
        internal_abort ? internal_abort.get() : nullptr);
    if (est != OperationStatus::Success) {
        return Result<TtsResult>::error(est, "Gagal memperoleh slot eksekusi TTS");
    }

    backend_registry_.enforce_model_quota(
        model_gate_.protected_model_keys(), engine_cfg.max_loaded_models);

    const std::atomic<bool>* abort_ptr = internal_abort ? internal_abort.get() : nullptr;
    return config_path.empty()
        ? tts->synthesize(config, request, engine_cfg, stream, abort_ptr)
        : tts->synthesize(config_path, request, engine_cfg, stream, abort_ptr);
}

Result<SttResult> RuntimeImpl::transcribe(const std::string& config_path,
                                          const SttRequest& request) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    SttConfig cfg;
    try {
        cfg = load_stt_config(config_path);
    } catch (const std::exception& e) {
        return Result<SttResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return transcribe_impl(cfg, config_path, request, internal_abort);
}

Result<SttResult> RuntimeImpl::transcribe(const SttConfig& config, const SttRequest& request) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return transcribe_impl(config, "", request, internal_abort);
}

SttHandle RuntimeImpl::transcribe_async(const std::string& config_path, SttRequest request) {
    SttConfig cfg;
    try {
        cfg = load_stt_config(config_path);
    } catch (const std::exception& e) {
        std::promise<Result<SttResult>> prom;
        prom.set_value(Result<SttResult>::error(OperationStatus::ErrorInvalidConfig, e.what()));
        return SttHandle(prom.get_future(), nullptr);
    }
    return transcribe_async(cfg, std::move(request));
}

SttHandle RuntimeImpl::transcribe_async(const SttConfig& config, SttRequest request) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        std::promise<Result<SttResult>> prom;
        prom.set_value(Result<SttResult>::error(OperationStatus::ErrorShutdown,
                                                "Runtime telah di-shutdown"));
        return SttHandle(prom.get_future(), nullptr);
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    auto future = std::async(std::launch::async,
        [this, job_guard = std::move(job_guard), internal_abort,
         cfg = config, req = std::move(request)]() mutable {
            struct GuardRelease {
                std::shared_ptr<JobGuard>& g;
                ~GuardRelease() { g.reset(); }
            } release_on_exit{job_guard};
            return this->transcribe_impl(cfg, "", req, internal_abort);
        });
    return SttHandle(std::move(future), internal_abort);
}

Result<TtsResult> RuntimeImpl::synthesize(const std::string& config_path,
                                          const TtsRequest& request, bool stream) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    TtsConfig cfg;
    try {
        cfg = load_tts_config(config_path);
    } catch (const std::exception& e) {
        return Result<TtsResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return synthesize_impl(cfg, config_path, request, stream, internal_abort);
}

Result<TtsResult> RuntimeImpl::synthesize(const TtsConfig& config,
                                          const TtsRequest& request, bool stream) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        return Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime telah di-shutdown");
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    return synthesize_impl(config, "", request, stream, internal_abort);
}

TtsHandle RuntimeImpl::synthesize_async(const std::string& config_path,
                                        TtsRequest request, bool stream) {
    TtsConfig cfg;
    try {
        cfg = load_tts_config(config_path);
    } catch (const std::exception& e) {
        std::promise<Result<TtsResult>> prom;
        prom.set_value(Result<TtsResult>::error(OperationStatus::ErrorInvalidConfig, e.what()));
        return TtsHandle(prom.get_future(), nullptr);
    }
    return synthesize_async(cfg, std::move(request), stream);
}

TtsHandle RuntimeImpl::synthesize_async(const TtsConfig& config,
                                        TtsRequest request, bool stream) {
    auto job_guard = try_begin_job();
    if (!job_guard) {
        std::promise<Result<TtsResult>> prom;
        prom.set_value(Result<TtsResult>::error(OperationStatus::ErrorShutdown,
                                                "Runtime telah di-shutdown"));
        return TtsHandle(prom.get_future(), nullptr);
    }
    auto internal_abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(internal_abort);
    auto future = std::async(std::launch::async,
        [this, job_guard = std::move(job_guard), internal_abort,
         cfg = config, req = std::move(request), stream]() mutable {
            struct GuardRelease {
                std::shared_ptr<JobGuard>& g;
                ~GuardRelease() { g.reset(); }
            } release_on_exit{job_guard};
            return this->synthesize_impl(cfg, "", req, stream, internal_abort);
        });
    return TtsHandle(std::move(future), internal_abort);
}

void RuntimeImpl::unpin_model(const std::string& model_path_or_key) {
    auto job_guard = try_begin_job();
    if (!job_guard) return;
    model_gate_.unpin(utils::canonical_model_key(model_path_or_key));
    const auto cfg = get_engine_config();
    backend_registry_.enforce_model_quota(model_gate_.protected_model_keys(), cfg.max_loaded_models);
}

void RuntimeImpl::reset_session(const std::string& config_path, const std::string& session_id) {
    auto job_guard = try_begin_job();
    if (!job_guard) return;
    for (auto& p : backend_registry_.providers_for(ModelModality::Llm)) {
        if (p->llm()) p->llm()->reset_session(config_path, session_id);
    }
}

void RuntimeImpl::reset_session(const std::string& session_id) {
    auto job_guard = try_begin_job();
    if (!job_guard) return;
    for (auto& p : backend_registry_.providers_for(ModelModality::Llm)) {
        if (p->llm()) p->llm()->reset_session(session_id);
    }
}

void RuntimeImpl::reset_all_sessions(const std::string& config_path) {
    auto job_guard = try_begin_job();
    if (!job_guard) return;
    for (auto& p : backend_registry_.providers_for(ModelModality::Llm)) {
        if (p->llm()) p->llm()->reset_all_sessions(config_path);
    }
}

void RuntimeImpl::shutdown() {
    {
        std::unique_lock<std::mutex> lock(shutdown_mutex_);
        if (is_shutdown_.exchange(true, std::memory_order_acq_rel)) {
            // Thread lain sudah memimpin shutdown; tunggu sampai selesai
            in_flight_cv_.wait(lock, [this]() { return shutdown_completed_; });
            return;
        }
    }

    // 1. Bangunkan dan batalkan request yang masih tertahan di antrean eksekusi
    execution_controller_.shutdown();
    model_gate_.shutdown();

    // 2. Beri sinyal stop seketika ke seluruh job aktif (dan tandai jobs_aborted_)
    abort_all_active_jobs();

    // 3. Tunggu hingga seluruh job aktif benar-benar keluar sebelum membebaskan resource
    {
        std::unique_lock<std::mutex> lock(shutdown_mutex_);
        in_flight_cv_.wait(lock, [this]() {
            return active_jobs_count_ == 0;
        });
    }

    // 4. Bersihkan seluruh provider backend (termasuk sesi & model masing-masing).
    backend_registry_.shutdown_all();

    {
        std::lock_guard<std::mutex> lock(shutdown_mutex_);
        shutdown_completed_ = true;
    }
    in_flight_cv_.notify_all();
}

} // namespace simulacrum::engine
