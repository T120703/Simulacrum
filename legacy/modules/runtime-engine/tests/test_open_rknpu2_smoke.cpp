#include "runtime-engine/runtime.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace simulacrum::engine;

int main() {
    const char* model_env = std::getenv("SIMULACRUM_OPEN_RKNPU2_MODEL");
    const char* config_env = std::getenv("SIMULACRUM_OPEN_RKNPU2_LLM_CONFIG");
    if ((!model_env || *model_env == '\0') && (!config_env || *config_env == '\0')) {
        std::cout << "SKIP: set SIMULACRUM_OPEN_RKNPU2_MODEL or SIMULACRUM_OPEN_RKNPU2_LLM_CONFIG\n";
        return 77;
    }

    uint32_t context_override = 0;
    if (const char* context_env = std::getenv("SIMULACRUM_OPEN_RKNPU2_CONTEXT")) {
        try {
            const auto parsed = std::stoul(context_env);
            if (parsed == 0 || parsed > 40960) throw std::out_of_range("context");
            context_override = static_cast<uint32_t>(parsed);
        } catch (...) {
            std::cerr << "SIMULACRUM_OPEN_RKNPU2_CONTEXT must be in [1, 40960]\n";
            return 2;
        }
    }

    try {
        Runtime runtime;
        EngineConfig engine_config;
        engine_config.execution_mode = ExecutionMode::Sequential;
        engine_config.max_concurrency = 1;
        runtime.configure_engine(engine_config);

        LlmConfig llm;
        if (config_env && *config_env != '\0') {
            llm = load_llm_config(config_env);
        } else {
            const std::filesystem::path model_path(model_env);
            llm.backend = "open_rknpu2";
            llm.model.path = model_path.string();
            llm.context.n_ctx = 1024;
            llm.open_rknpu2.context_tokens = 0; // exercise context.n_ctx fallback
            llm.open_rknpu2.prefill_chunk_tokens = 128;
            llm.open_rknpu2.prefill_lanes = 1;
            llm.open_rknpu2.compute_threads = 4;
            llm.open_rknpu2.npu_core_mask = 7;
            llm.open_rknpu2.cpu_affinity_mask = 0xf0;
            llm.open_rknpu2.autotune_enabled = false;
            llm.open_rknpu2.attention_tile_tokens = 512;
            llm.sampler.mode = "standard";
            llm.sampler.temperature = 0.35f;
            llm.sampler.top_p = 0.90f;
            llm.sampler.top_k = 30;
            llm.sampler.min_p = 0.05f;
            llm.sampler.penalty_last_n = 64;
            llm.sampler.penalty_repeat = 1.1f;
            llm.sampler.penalty_freq = 0.0f;
            llm.sampler.penalty_present = 0.0f;
            llm.sampler.seed = 42;
            llm.thinking_mode = "disabled";
            llm.system_prompt = "Jawab singkat dan jelas.";
        }
        if (llm.backend != "open_rknpu2") {
            std::cerr << "Config backend is not open_rknpu2: " << llm.backend << '\n';
            return 2;
        }
        if (context_override != 0) {
            llm.context.n_ctx = context_override;
            llm.open_rknpu2.context_tokens = context_override;
        }
        const std::filesystem::path model_path(llm.model.path);
        if (!std::filesystem::exists(model_path)) {
            std::cerr << "Model path does not exist: " << model_path << '\n';
            return 2;
        }

        GenerationRequest request;
        request.messages.push_back({"user", "Sebutkan satu warna."});
        request.max_tokens = 24;
        request.reset_generate = true;
        request.strip_thinking = true;

        std::cout << "Running runtime-engine backend=open_rknpu2 context="
                  << llm.resolved_open_rknpu2_context_tokens() << " model="
                  << model_path << " config=" << (config_env ? config_env : "<in-memory>")
                  << "\n" << std::flush;
        auto result = runtime.generate(llm, request, false, true);
        if (!result.ok()) {
            std::cerr << "Inference failed: " << operation_status_name(result.status)
                      << " - " << result.error_message << '\n';
            return 1;
        }
        if (result.value.text.empty()) {
            std::cerr << "Inference returned empty text\n";
            return 1;
        }
        std::cout << "Output: " << result.value.text << '\n'
                  << "PASS: runtime-engine produced output via the selected open_rknpu2 provider\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Smoke test exception: " << error.what() << '\n';
        return 1;
    }
}
