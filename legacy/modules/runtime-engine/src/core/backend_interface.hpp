// modules/runtime-engine/src/core/backend_interface.hpp
#pragma once

#include "runtime-engine/batch_generation.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/runtime_status.hpp"
#include "runtime-engine/stt_types.hpp"
#include "runtime-engine/tts_types.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::engine {

enum class ModelModality { Llm, Embedding, Stt, Tts };

inline const char* modality_name(ModelModality m) {
    switch (m) {
        case ModelModality::Llm:       return "llm";
        case ModelModality::Embedding: return "embedding";
        case ModelModality::Stt:       return "stt";
        case ModelModality::Tts:       return "tts";
    }
    return "unknown";
}

struct BackendCapabilities {
    bool llm = false;
    bool embedding = false;
    bool stt = false;
    bool tts = false;

    bool supports(ModelModality m) const {
        switch (m) {
            case ModelModality::Llm:       return llm;
            case ModelModality::Embedding: return embedding;
            case ModelModality::Stt:       return stt;
            case ModelModality::Tts:       return tts;
        }
        return false;
    }
};

struct ResidentModelInfo {
    std::string                           model_key;
    ModelModality                         modality = ModelModality::Llm;
    bool                                  in_use = false;
    std::chrono::steady_clock::time_point last_used{};
    size_t                                estimated_ram_bytes = 0;
};

// Di definisi bersama agar provider dan pipeline memakai tipe yang sama.
struct MultiSeqSlotInput {
    size_t                   input_index = 0;
    LlmConfig                item_config;
    const GenerationRequest* request = nullptr;
};

// ================= CAPABILITY INTERFACES =================

class ILlmBackend {
public:
    virtual ~ILlmBackend() = default;

    virtual Result<GenerationResult> generate(
        const std::string& config_path,
        const std::string& session_id,
        const GenerationRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        bool collect_metrics,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual Result<GenerationResult> generate(
        const LlmConfig& config,
        const std::string& session_id,
        const GenerationRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        bool collect_metrics,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual void generate_multi_sequence(
        const LlmConfig& base_config,
        const std::string& session_id,
        const std::vector<MultiSeqSlotInput>& inputs,
        const EngineConfig& engine_cfg,
        bool stream,
        bool collect_metrics,
        bool fail_fast,
        std::vector<BatchGenerationResult::Item>& out_items,
        const std::shared_ptr<std::atomic<bool>>& batch_abort,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual void preload(const std::string& config_path, const EngineConfig& engine_cfg) = 0;
    virtual void preload(const LlmConfig& config,
                         const std::string& session_id,
                         const EngineConfig& engine_cfg) {
        (void)config; (void)session_id; (void)engine_cfg;
    }
    virtual void reset_session(const std::string& config_path, const std::string& session_id) = 0;
    virtual void reset_session(const std::string& session_id) = 0;
    virtual void reset_all_sessions(const std::string& config_path) = 0;
};

class IEmbeddingBackend {
public:
    virtual ~IEmbeddingBackend() = default;

    virtual Result<EmbeddingResult> embed(
        const std::string& config_path,
        const EmbeddingRequest& request,
        const EngineConfig& engine_cfg) = 0;

    virtual Result<BatchEmbeddingResult> embed_batch(
        const std::string& config_path,
        const BatchEmbeddingRequest& request,
        const EngineConfig& engine_cfg) = 0;

    virtual void preload(const std::string& config_path, const EngineConfig& engine_cfg) = 0;
    virtual void preload(const LlmConfig& config,
                         const std::string& session_id,
                         const EngineConfig& engine_cfg) {
        (void)config; (void)session_id; (void)engine_cfg;
    }
};

class ISttBackend {
public:
    virtual ~ISttBackend() = default;

    virtual Result<SttResult> transcribe(
        const std::string& config_path,
        const SttRequest& request,
        const EngineConfig& engine_cfg,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual Result<SttResult> transcribe(
        const SttConfig& config,
        const SttRequest& request,
        const EngineConfig& engine_cfg,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual void preload(const std::string& config_path, const EngineConfig& engine_cfg) = 0;
    virtual void preload(const LlmConfig& config,
                         const std::string& session_id,
                         const EngineConfig& engine_cfg) {
        (void)config; (void)session_id; (void)engine_cfg;
    }
};

class ITtsBackend {
public:
    virtual ~ITtsBackend() = default;

    virtual Result<TtsResult> synthesize(
        const std::string& config_path,
        const TtsRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual Result<TtsResult> synthesize(
        const TtsConfig& config,
        const TtsRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        const std::atomic<bool>* runtime_abort) = 0;

    virtual void preload(const std::string& config_path, const EngineConfig& engine_cfg) = 0;
    virtual void preload(const LlmConfig& config,
                         const std::string& session_id,
                         const EngineConfig& engine_cfg) {
        (void)config; (void)session_id; (void)engine_cfg;
    }
};

// ================= BASE PROVIDER INTERFACE =================

class IBackendProvider {
public:
    virtual ~IBackendProvider() = default;

    virtual std::string name() const = 0;
    virtual BackendCapabilities capabilities() const = 0;

    virtual OperationStatus initialize(const EngineConfig& cfg, std::string& err_out) = 0;
    virtual void update_config(const EngineConfig& cfg) = 0;
    virtual void shutdown() = 0;

    virtual std::vector<ResidentModelInfo> resident_models() const = 0;
    virtual void evict_idle_model(const std::string& model_key) = 0;

    virtual ILlmBackend*       llm()       { return nullptr; }
    virtual IEmbeddingBackend* embedding() { return nullptr; }
    virtual ISttBackend*       stt()       { return nullptr; }
    virtual ITtsBackend*       tts()       { return nullptr; }
};

} // namespace simulacrum::engine
