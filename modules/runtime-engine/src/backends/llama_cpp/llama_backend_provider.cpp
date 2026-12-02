// modules/runtime-engine/src/backends/llama_cpp/llama_backend_provider.cpp
#include "backends/llama_cpp/llama_backend_provider.hpp"

namespace simulacrum::engine {

OperationStatus LlamaBackendProvider::initialize(const EngineConfig& cfg, std::string&) {
    std::lock_guard<std::mutex> lock(init_mutex_);
    if (!initialized_) {
        BackendManager::retain();
        BackendConfig bcfg;
        bcfg.backend_plugins_path = cfg.backend_plugins_path;
        bcfg.enable_npu = cfg.enable_npu;
        bcfg.verbose_logging = cfg.verbose;
        BackendManager::initialize(bcfg);
        initialized_ = true;
    }
    return OperationStatus::Success;
}

void LlamaBackendProvider::update_config(const EngineConfig& cfg) {
    std::lock_guard<std::mutex> lock(init_mutex_);
    if (initialized_) BackendManager::set_verbose(cfg.verbose);
}

void LlamaBackendProvider::shutdown() {
    std::lock_guard<std::mutex> lock(init_mutex_);
    if (!initialized_) return;
    session_manager_.shutdown();
    embedding_engine_.shutdown();
    ModelManager::release_unused();
    BackendManager::release();
    initialized_ = false;
}

std::vector<ResidentModelInfo> LlamaBackendProvider::resident_models() const {
    auto out = session_manager_.resident_models();
    auto emb = embedding_engine_.resident_models();
    out.insert(out.end(), emb.begin(), emb.end());
    return out;
}

void LlamaBackendProvider::evict_idle_model(const std::string& model_key) {
    session_manager_.evict_idle_model(model_key);
    embedding_engine_.evict_idle_model(model_key);
    ModelManager::release_unused();
}

Result<GenerationResult> LlamaBackendProvider::generate(
    const std::string& config_path, const std::string& session_id,
    const GenerationRequest& request, const EngineConfig& engine_cfg,
    bool stream, bool collect_metrics, const std::atomic<bool>* runtime_abort) {

    SessionLease lease(session_manager_.get_or_create(config_path, session_id, engine_cfg));
    if (!lease) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
                                               "Gagal inisialisasi sesi");
    }
    std::lock_guard<std::mutex> lock(lease->mutex);
    if (!lease->valid()) {
        return Result<GenerationResult>::error(lease->load_status, lease->load_error);
    }
    return GenerationPipeline::execute(
        *lease, config_path, request, engine_cfg, stream, collect_metrics, runtime_abort);
}

Result<GenerationResult> LlamaBackendProvider::generate(
    const LlmConfig& config, const std::string& session_id,
    const GenerationRequest& request, const EngineConfig& engine_cfg,
    bool stream, bool collect_metrics, const std::atomic<bool>* runtime_abort) {

    SessionLease lease(session_manager_.get_or_create(config, session_id, engine_cfg));
    if (!lease) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
                                               "Gagal inisialisasi sesi");
    }
    std::lock_guard<std::mutex> lock(lease->mutex);
    if (!lease->valid()) {
        return Result<GenerationResult>::error(lease->load_status, lease->load_error);
    }
    return GenerationPipeline::execute(
        *lease, config.model.path, request, engine_cfg, stream, collect_metrics, runtime_abort);
}

void LlamaBackendProvider::generate_multi_sequence(
    const LlmConfig& base_config, const std::string& session_id,
    const std::vector<MultiSeqSlotInput>& inputs, const EngineConfig& engine_cfg,
    bool stream, bool collect_metrics, bool fail_fast,
    std::vector<BatchGenerationResult::Item>& out_items,
    const std::shared_ptr<std::atomic<bool>>& batch_abort,
    const std::atomic<bool>* runtime_abort) {

    SessionLease lease(session_manager_.get_or_create(base_config, session_id, engine_cfg));
    if (!lease) {
        for (const auto& s : inputs) {
            out_items[s.input_index].status = OperationStatus::ErrorInternal;
            out_items[s.input_index].error_message = "Gagal inisialisasi sesi multi-sequence";
        }
        return;
    }
    std::lock_guard<std::mutex> lock(lease->mutex);
    BatchGenerationPipeline::execute_multi_sequence(
        *lease, inputs, stream, collect_metrics, fail_fast, out_items, batch_abort, runtime_abort);
}

void LlamaBackendProvider::preload(const LlmConfig& config,
                                   const std::string& session_id,
                                   const EngineConfig& engine_cfg) {
    std::string sid = session_id;
    if (sid.empty()) sid = config.session_id;
    if (sid.empty()) sid = engine_cfg.session.default_session_id;
    if (sid.empty()) sid = "default";
    (void)session_manager_.get_or_create(config, sid, engine_cfg);
}

void LlamaBackendProvider::preload(const std::string& config_path, const EngineConfig& engine_cfg) {
    if (utils::detect_config_type(config_path) == utils::ConfigType::Embedding) {
        embedding_engine_.preload(config_path, engine_cfg);
        return;
    }
    std::string sid = load_llm_config(config_path).session_id;
    if (sid.empty()) sid = engine_cfg.session.default_session_id;
    if (sid.empty()) sid = "default";
    (void)session_manager_.get_or_create(config_path, sid, engine_cfg);
}

void LlamaBackendProvider::reset_session(const std::string& config_path,
                                         const std::string& session_id) {
    session_manager_.reset_session(config_path, session_id);
}

void LlamaBackendProvider::reset_session(const std::string& session_id) {
    session_manager_.reset_session(session_id);
}

void LlamaBackendProvider::reset_all_sessions(const std::string& config_path) {
    session_manager_.reset_all_sessions(config_path);
}

Result<EmbeddingResult> LlamaBackendProvider::embed(
    const std::string& config_path, const EmbeddingRequest& request,
    const EngineConfig& engine_cfg) {
    return embedding_engine_.embed(config_path, request, engine_cfg);
}

Result<BatchEmbeddingResult> LlamaBackendProvider::embed_batch(
    const std::string& config_path, const BatchEmbeddingRequest& request,
    const EngineConfig& engine_cfg) {
    return embedding_engine_.embed_batch(config_path, request, engine_cfg);
}

} // namespace simulacrum::engine
