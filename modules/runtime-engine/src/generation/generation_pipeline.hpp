#pragma once

#include "runtime-engine/runtime_status.hpp"
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/engine_config.hpp"
#include "generation/session_manager.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace simulacrum::engine {

class GenerationPipeline {
public:
    static Result<GenerationResult> execute(
        GenerationSession& session,
        const std::string& config_path,
        const GenerationRequest& request,
        const EngineConfig& engine_cfg,
        bool stream,
        bool collect_metrics,
        const std::atomic<bool>* runtime_abort = nullptr
    );

    static std::string apply_chat_template(
        const GenerationSession& session,
        const std::vector<GenerationRequest::ChatMessage>& messages,
        const GenerationRequest& request,
        bool add_assistant
    );

    // Dipakai continuous batching: tiap slot bisa punya chat_template / thinking /
    // reasoning_format sendiri walau berbagi satu ExecutionContext.
    static std::string apply_chat_template(
        const std::shared_ptr<Model>& model,
        const LlmConfig& config,
        const std::vector<GenerationRequest::ChatMessage>& messages,
        const GenerationRequest& request,
        bool add_assistant
    );
};

} // namespace simulacrum::engine
