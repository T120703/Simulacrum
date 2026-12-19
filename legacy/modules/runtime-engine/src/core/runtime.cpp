// modules/runtime-engine/src/runtime.cpp
#include "runtime-engine/runtime.hpp"
#include "backend/backend_manager.hpp"
#include "model/model_manager.hpp"
#include "core/runtime_impl.hpp"

#include <future>

namespace simulacrum::engine {

Runtime::Runtime() : impl_(std::make_unique<RuntimeImpl>()) {}

Runtime::~Runtime() {
    if (impl_) impl_->shutdown();
}

void Runtime::configure_engine(const std::string& engine_config_path) {
    if (impl_) impl_->configure_engine(engine_config_path);
}

void Runtime::configure_engine(const EngineConfig& config) {
    if (impl_) impl_->configure_engine(config);
}

GenerationHandle Runtime::generate_async(const std::string& config_path,
                                        GenerationRequest request,
                                        bool stream,
                                        bool collect_metrics) {
    if (!impl_) {
        // Return dummy failed handle jika runtime sudah shutdown
        std::promise<Result<GenerationResult>> prom;
        prom.set_value(Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return GenerationHandle(prom.get_future(), nullptr);
    }
    return impl_->generate_async(config_path, std::move(request), stream, collect_metrics);
}

GenerationHandle Runtime::generate_async(const LlmConfig& config,
                                        GenerationRequest request,
                                        bool stream,
                                        bool collect_metrics) {
    if (!impl_) {
        std::promise<Result<GenerationResult>> prom;
        prom.set_value(Result<GenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return GenerationHandle(prom.get_future(), nullptr);
    }
    return impl_->generate_async(config, std::move(request), stream, collect_metrics);
}

Result<GenerationResult> Runtime::generate(const std::string& config_path, const GenerationRequest& request,
                                           bool stream, bool collect_metrics) {
    // Fungsi sinkron cukup memanggil async dan langsung menunggu (.get())
    return generate_async(config_path, GenerationRequest(request), stream, collect_metrics).get();
}

Result<GenerationResult> Runtime::generate(const LlmConfig& config, const GenerationRequest& request,
                                           bool stream, bool collect_metrics) {
    return generate_async(config, GenerationRequest(request), stream, collect_metrics).get();
}

Result<EmbeddingResult> Runtime::embed(const std::string& config_path, const EmbeddingRequest& request) {
    if (!impl_) return Result<EmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->embed(config_path, request);
}

Result<EmbeddingResult> Runtime::embed(const std::string& config_path, const std::string& text) {
    EmbeddingRequest request;
    request.text = text;
    return embed(config_path, request);
}

Result<BatchEmbeddingResult> Runtime::embed_batch(const std::string& config_path, const BatchEmbeddingRequest& request) {
    if (!impl_) return Result<BatchEmbeddingResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->embed_batch(config_path, request);
}

Result<BatchGenerationResult> Runtime::generate_batch(const BatchGenerationRequest& request,
                                                      bool stream, bool collect_metrics) {
    return generate_batch_async(BatchGenerationRequest(request), stream, collect_metrics).get();
}

BatchGenerationHandle Runtime::generate_batch_async(BatchGenerationRequest request,
                                                    bool stream, bool collect_metrics) {
    if (!impl_) {
        std::promise<Result<BatchGenerationResult>> prom;
        prom.set_value(Result<BatchGenerationResult>::error(
            OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return BatchGenerationHandle(prom.get_future(), nullptr);
    }
    return impl_->generate_batch_async(std::move(request), stream, collect_metrics);
}

Result<BatchGenerationResult> Runtime::generate_batch(const std::string& config_path,
                                                      const std::vector<GenerationRequest>& requests,
                                                      bool stream, bool collect_metrics) {
    if (!impl_) return Result<BatchGenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->generate_batch(config_path, requests, stream, collect_metrics);
}

Result<BatchGenerationResult> Runtime::generate_batch(const LlmConfig& config,
                                                      const std::vector<GenerationRequest>& requests,
                                                      bool stream, bool collect_metrics) {
    if (!impl_) return Result<BatchGenerationResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->generate_batch(config, requests, stream, collect_metrics);
}

void Runtime::preload(const std::vector<std::string>& config_paths) {
    if (impl_) impl_->preload(config_paths);
}
void Runtime::preload(const LlmConfig& llm_config,
                      const std::vector<std::string>& extra_config_paths) {
    if (impl_) impl_->preload(llm_config, extra_config_paths);
}

Result<SttResult> Runtime::transcribe(const std::string& config_path, const SttRequest& request) {
    if (!impl_) return Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->transcribe(config_path, request);
}
Result<SttResult> Runtime::transcribe(const SttConfig& config, const SttRequest& request) {
    if (!impl_) return Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->transcribe(config, request);
}
SttHandle Runtime::transcribe_async(const std::string& config_path, SttRequest request) {
    if (!impl_) {
        std::promise<Result<SttResult>> prom;
        prom.set_value(Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return SttHandle(prom.get_future(), nullptr);
    }
    return impl_->transcribe_async(config_path, std::move(request));
}
SttHandle Runtime::transcribe_async(const SttConfig& config, SttRequest request) {
    if (!impl_) {
        std::promise<Result<SttResult>> prom;
        prom.set_value(Result<SttResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return SttHandle(prom.get_future(), nullptr);
    }
    return impl_->transcribe_async(config, std::move(request));
}

Result<TtsResult> Runtime::synthesize(const std::string& config_path, const TtsRequest& request, bool stream) {
    if (!impl_) return Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->synthesize(config_path, request, stream);
}
Result<TtsResult> Runtime::synthesize(const TtsConfig& config, const TtsRequest& request, bool stream) {
    if (!impl_) return Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown");
    return impl_->synthesize(config, request, stream);
}
TtsHandle Runtime::synthesize_async(const std::string& config_path, TtsRequest request, bool stream) {
    if (!impl_) {
        std::promise<Result<TtsResult>> prom;
        prom.set_value(Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return TtsHandle(prom.get_future(), nullptr);
    }
    return impl_->synthesize_async(config_path, std::move(request), stream);
}
TtsHandle Runtime::synthesize_async(const TtsConfig& config, TtsRequest request, bool stream) {
    if (!impl_) {
        std::promise<Result<TtsResult>> prom;
        prom.set_value(Result<TtsResult>::error(OperationStatus::ErrorShutdown, "Runtime sudah di-shutdown"));
        return TtsHandle(prom.get_future(), nullptr);
    }
    return impl_->synthesize_async(config, std::move(request), stream);
}

void Runtime::unpin_model(const std::string& model_path_or_key) {
    if (impl_) impl_->unpin_model(model_path_or_key);
}

void Runtime::reset_session(const std::string& config_path, const std::string& session_id) {
    if (impl_) impl_->reset_session(config_path, session_id);
}

void Runtime::reset_session(const std::string& session_id) {
    if (impl_) impl_->reset_session(session_id);
}

void Runtime::reset_all_sessions(const std::string& config_path) {
    if (impl_) impl_->reset_all_sessions(config_path);
}

void Runtime::shutdown() {
    if (impl_) impl_->shutdown();
}

} // namespace simulacrum::engine
