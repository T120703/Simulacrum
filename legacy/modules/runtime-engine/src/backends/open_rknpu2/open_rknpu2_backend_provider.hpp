#pragma once

#include "core/backend_interface.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace simulacrum::engine {

class OpenRknpu2BackendProvider final : public IBackendProvider, public ILlmBackend {
public:
    OpenRknpu2BackendProvider() = default;
    ~OpenRknpu2BackendProvider() override { shutdown(); }

    std::string name() const override { return "open_rknpu2"; }
    BackendCapabilities capabilities() const override {
        return BackendCapabilities{/*llm=*/true, /*embedding=*/false,
                                   /*stt=*/false, /*tts=*/false};
    }

    OperationStatus initialize(const EngineConfig&, std::string&) override;
    void update_config(const EngineConfig&) override;
    void shutdown() override;
    std::vector<ResidentModelInfo> resident_models() const override;
    void evict_idle_model(const std::string& model_key) override;
    ILlmBackend* llm() override { return this; }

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
    void preload(const LlmConfig& config, const std::string& session_id,
                 const EngineConfig& engine_cfg) override;
    void reset_session(const std::string&, const std::string&) override {}
    void reset_session(const std::string&) override {}
    void reset_all_sessions(const std::string&) override {}

private:
    struct ModelHandle;
    std::shared_ptr<ModelHandle> get_or_load(const LlmConfig& config,
                                             OperationStatus& status,
                                             std::string& error);
    Result<GenerationResult> generate_with_config(
        const LlmConfig& config, const std::string& session_id,
        const GenerationRequest& request, bool stream,
        const std::atomic<bool>* runtime_abort,
        const std::atomic<bool>* secondary_abort = nullptr);

    mutable std::mutex mutex_;
    bool initialized_ = false;
    std::unordered_map<std::string, std::shared_ptr<ModelHandle>> models_;
};

} // namespace simulacrum::engine
