// modules/runtime-engine/include/runtime-engine/runtime.hpp
#pragma once

#include "runtime-engine/runtime_status.hpp"
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/embedding_identity.hpp"
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/generation_handle.hpp"
#include "runtime-engine/batch_generation.hpp"
#include "runtime-engine/stt_types.hpp"
#include "runtime-engine/tts_types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::engine {

class RuntimeImpl;

class Runtime {
public:
    Runtime();
    ~Runtime();

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    void configure_engine(const std::string& engine_config_path);
    void configure_engine(const EngineConfig& config);

    // API Non-blocking (Asynchronous)
    GenerationHandle generate_async(
        const std::string& config_path,
        GenerationRequest request,
        bool stream = false,
        bool collect_metrics = false
    );

    // API Sinkron tetap ada sebagai wrapper praktis
    Result<GenerationResult> generate(
        const std::string& config_path,
        const GenerationRequest& request,
        bool stream = false,
        bool collect_metrics = false
    );

    // ================= GENERATION: VIA IN-MEMORY STRUCT =================
    Result<GenerationResult> generate(
        const LlmConfig& config,
        const GenerationRequest& request,
        bool stream = false,
        bool collect_metrics = false
    );

    GenerationHandle generate_async(
        const LlmConfig& config,
        GenerationRequest request,
        bool stream = false,
        bool collect_metrics = false
    );

    Result<EmbeddingResult> embed(
        const std::string& config_path,
        const EmbeddingRequest& request
    );

    Result<EmbeddingResult> embed(
        const std::string& config_path,
        const std::string& text
    );

    Result<BatchEmbeddingResult> embed_batch(
        const std::string& config_path,
        const BatchEmbeddingRequest& request
    );

    // ================= BATCH GENERATION (HYBRID: MULTI-CONTEXT + MULTI-SEQUENCE) =================
    // Satu entry point: item stateless dengan Model+Context sama otomatis digabung
    // menjadi satu grup continuous-batching; item stateful/reuse KV tetap memakai sesi sendiri.
    Result<BatchGenerationResult> generate_batch(
        const BatchGenerationRequest& request,
        bool stream = false,
        bool collect_metrics = false
    );

    BatchGenerationHandle generate_batch_async(
        BatchGenerationRequest request,
        bool stream = false,
        bool collect_metrics = false
    );

    // Convenience wrapper: membangun BatchGenerationRequest dari satu config + banyak request.
    Result<BatchGenerationResult> generate_batch(
        const std::string& config_path,
        const std::vector<GenerationRequest>& requests,
        bool stream = false,
        bool collect_metrics = false
    );

    Result<BatchGenerationResult> generate_batch(
        const LlmConfig& config,
        const std::vector<GenerationRequest>& requests,
        bool stream = false,
        bool collect_metrics = false
    );

    // ================= STT =================
    Result<SttResult> transcribe(const std::string& config_path, const SttRequest& request);
    Result<SttResult> transcribe(const SttConfig& config, const SttRequest& request);
    SttHandle         transcribe_async(const std::string& config_path, SttRequest request);
    SttHandle         transcribe_async(const SttConfig& config, SttRequest request);

    // ================= TTS =================
    Result<TtsResult> synthesize(const std::string& config_path, const TtsRequest& request, bool stream = false);
    Result<TtsResult> synthesize(const TtsConfig& config, const TtsRequest& request, bool stream = false);
    TtsHandle         synthesize_async(const std::string& config_path, TtsRequest request, bool stream = false);
    TtsHandle         synthesize_async(const TtsConfig& config, TtsRequest request, bool stream = false);

    // ================= MODEL RESIDENCY CONTROL =================
    // Lepas pin_in_memory agar model bisa dieviksi LRU.
    void unpin_model(const std::string& model_path_or_key);

    void reset_session(const std::string& config_path, const std::string& session_id);
    void reset_session(const std::string& session_id);
    void reset_all_sessions(const std::string& config_path);

    void preload(const std::vector<std::string>& config_paths);
    void preload(const std::string& config_path);
    void preload(const LlmConfig& llm_config,
                 const std::vector<std::string>& extra_config_paths = {});

    void shutdown();

private:
    std::unique_ptr<RuntimeImpl> impl_;
};

} // namespace simulacrum::engine
