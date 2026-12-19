// modules/runtime-engine/src/backends/llama_cpp/llama_backend_provider.hpp
#pragma once

#include "core/backend_interface.hpp"

#include "backend/backend_manager.hpp"
#include "embedding/embedding_engine.hpp"
#include "generation/batch_generation_pipeline.hpp"
#include "generation/generation_pipeline.hpp"
#include "generation/session_manager.hpp"
#include "model/model_manager.hpp"
#include "utils/file_utils.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace simulacrum::engine {

// Adaptor yang membungkus pipeline llama.cpp yang sudah ada di balik
// IBackendProvider / ILlmBackend / IEmbeddingBackend.
class LlamaBackendProvider final
    : public IBackendProvider,
      public ILlmBackend,
      public IEmbeddingBackend {
public:
    LlamaBackendProvider() = default;
    ~LlamaBackendProvider() override { shutdown(); }

    std::string name() const override { return "llama_cpp"; }
    BackendCapabilities capabilities() const override {
        return BackendCapabilities{/*llm=*/true, /*embedding=*/true,
                                   /*stt=*/false, /*tts=*/false};
    }

    OperationStatus initialize(const EngineConfig& cfg, std::string& err_out) override;
    void update_config(const EngineConfig& cfg) override;
    void shutdown() override;

    std::vector<ResidentModelInfo> resident_models() const override;
    void evict_idle_model(const std::string& model_key) override;

    ILlmBackend*       llm() override       { return this; }
    IEmbeddingBackend* embedding() override { return this; }

    Result<GenerationResult> generate(
        const std::string& config_path, const std::string& session_id,
        const GenerationRequest& request, const EngineConfig& engine_cfg,
        bool stream, bool collect_metrics, const std::atomic<bool>* runtime_abort) override;

    Result<GenerationResult> generate(
        const LlmConfig& config, const std::string& session_id,
        const GenerationRequest& request, const EngineConfig& engine_cfg,
        bool stream, bool collect_metrics, const std::atomic<bool>* runtime_abort) override;

    void generate_multi_sequence(
        const LlmConfig& base_config, const std::string& session_id,
        const std::vector<MultiSeqSlotInput>& inputs, const EngineConfig& engine_cfg,
        bool stream, bool collect_metrics, bool fail_fast,
        std::vector<BatchGenerationResult::Item>& out_items,
        const std::shared_ptr<std::atomic<bool>>& batch_abort,
        const std::atomic<bool>* runtime_abort) override;

    void preload(const std::string& config_path, const EngineConfig& engine_cfg) override;
    void preload(const LlmConfig& config,
                 const std::string& session_id,
                 const EngineConfig& engine_cfg) override;
    void reset_session(const std::string& config_path, const std::string& session_id) override;
    void reset_session(const std::string& session_id) override;
    void reset_all_sessions(const std::string& config_path) override;

    Result<EmbeddingResult> embed(
        const std::string& config_path, const EmbeddingRequest& request,
        const EngineConfig& engine_cfg) override;

    Result<BatchEmbeddingResult> embed_batch(
        const std::string& config_path, const BatchEmbeddingRequest& request,
        const EngineConfig& engine_cfg) override;

private:
    std::mutex init_mutex_;
    bool initialized_ = false;
    GenerationSessionManager session_manager_;
    EmbeddingEngine embedding_engine_;
};

} // namespace simulacrum::engine
