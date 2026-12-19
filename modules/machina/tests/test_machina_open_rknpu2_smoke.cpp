#include "machina/machina.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace simulacrum::machina;
namespace fs = std::filesystem;
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST FAILED: " + message);
}
ModelConfig base_config(const std::string& path) {
    ModelConfig config; config.modality = Modality::Llm; config.backend = "open_rknpu2"; config.path = path; config.context_length = 1024; return config;
}
GenerateRequest prompt_request(const std::string& prompt) {
    GenerateRequest request; request.input = TextInput{prompt, {}, {}}; request.options.max_tokens = 16; return request;
}
void test_contracts(const fs::path& temp_dir) {
    const auto config_path = temp_dir / "model.json";
    {
        std::ofstream out(config_path);
        out << R"({"modality":"llm","backend":"open_rknpu2","path":"/models/test.rkopen","context_length":8192,"threads":4,"params":{"system_prompt":"Jawab singkat.","thinking_mode":"disabled","sampler":{"mode":"standard","temperature":0.35,"top_p":0.9,"top_k":30,"min_p":0.05,"penalty_last_n":64,"penalty_repeat":1.1,"penalty_freq":0.2,"penalty_present":0.1,"seed":42}},"backends":{"open_rknpu2":{"context_tokens":4096,"prefill_chunk_tokens":128,"prefill_lanes":2,"compute_threads":4,"npu_core_mask":7,"cpu_affinity_mask":240,"autotune_enabled":false,"tuning_cache_path":"/cache/rknpu","attention_tile_tokens":256}}})";
        require(static_cast<bool>(out), "failed writing JSON fixture");
    }
    const auto parsed = load_model_config(config_path.string());
    const auto options = parsed.backend_options("open_rknpu2");
    require(parsed.modality == Modality::Llm && parsed.backend == "open_rknpu2", "JSON modality/backend parse failed");
    require(options.get_uint32("context_tokens") == 4096 && options.get_uint32("prefill_chunk_tokens") == 128 &&
        options.get_uint32("prefill_lanes") == 2 && options.get_uint32("compute_threads") == 4 &&
        options.get_uint32("npu_core_mask") == 7 && options.get_uint64("cpu_affinity_mask") == 240 &&
        !options.get_bool("autotune_enabled", true) && options.get_string("tuning_cache_path") == "/cache/rknpu" &&
        options.get_uint32("attention_tile_tokens") == 256, "backend options mismatch");

    Machina machina;
    MachinaConfig env; env.default_backends.llm = "open_rknpu2";
    machina.configure(ConfigSource<MachinaConfig>(env));
    {
        auto config = base_config("/models/test.rkopen"); config.modality = Modality::Embedding;
        const auto result = machina.generate(ConfigSource<ModelConfig>(config), prompt_request("hello"));
        require(!result && result.status == OperationStatus::ErrorUnsupportedModality, "Embedding modality was not rejected");
    }
    const std::vector<std::pair<std::string, OptionValue>> invalid{
        {"prefill_chunk_tokens", int64_t{0}}, {"prefill_chunk_tokens", int64_t{-5}},
        {"prefill_lanes", int64_t{0}}, {"prefill_lanes", int64_t{3}}, {"prefill_lanes", std::string("two")},
        {"compute_threads", int64_t{0}}, {"npu_core_mask", int64_t{0}}, {"npu_core_mask", int64_t{8}},
        {"cpu_affinity_mask", int64_t{-1}}, {"autotune_enabled", std::string("false")},
        {"attention_tile_tokens", int64_t{0}}, {"unknown_npu_flag", true}};
    for (const auto& item : invalid) {
        auto config = base_config("/models/nonexistent.rkopen");
        config.backend_options("open_rknpu2")[item.first] = item.second;
        const auto result = machina.generate(ConfigSource<ModelConfig>(config), prompt_request("check"));
        require(!result && result.status == OperationStatus::ErrorInvalidConfig, "invalid option not rejected: " + item.first);
    }
    {
        auto config = base_config((temp_dir / "missing.rkopen").string());
        const auto result = machina.generate(ConfigSource<ModelConfig>(config), prompt_request("check"));
        require(!result && result.status == OperationStatus::ErrorModelNotFound, "missing model status mismatch");
    }
    {
        const auto file = temp_dir / "dummy.bin"; std::ofstream out(file); out << "dummy"; out.close();
        auto config = base_config(file.string());
        const auto result = machina.generate(ConfigSource<ModelConfig>(config), prompt_request("check"));
        require(!result && result.status == OperationStatus::ErrorInvalidConfig, "wrong model extension accepted");
    }
    machina.shutdown();
    std::cout << "PASS: open_rknpu2 option & contract validation\n";
}
} // namespace

int main() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp_dir = fs::temp_directory_path() / ("machina-open-rknpu2-test-" + std::to_string(stamp));
    try { fs::create_directories(temp_dir); test_contracts(temp_dir); fs::remove_all(temp_dir); }
    catch (const std::exception& error) { fs::remove_all(temp_dir); std::cerr << error.what() << '\n'; return 1; }
    const char* model_env = std::getenv("SIMULACRUM_OPEN_RKNPU2_MODEL");
    const char* config_env = std::getenv("SIMULACRUM_OPEN_RKNPU2_LLM_CONFIG");
    if ((!model_env || !*model_env) && (!config_env || !*config_env)) {
        std::cout << "SKIP: set SIMULACRUM_OPEN_RKNPU2_MODEL or SIMULACRUM_OPEN_RKNPU2_LLM_CONFIG\n"; return 77;
    }
    uint32_t context_override = 0;
    if (const char* value = std::getenv("SIMULACRUM_OPEN_RKNPU2_CONTEXT")) {
        try { const auto context = std::stoul(value); if (!context || context > 40960) throw std::out_of_range("context"); context_override = static_cast<uint32_t>(context); }
        catch (...) { std::cerr << "SIMULACRUM_OPEN_RKNPU2_CONTEXT must be in [1, 40960]\n"; return 2; }
    }
    try {
        Machina machina; MachinaConfig env; env.execution_mode = ExecutionMode::Sequential; env.max_concurrency = 1; env.default_backends.llm = "open_rknpu2"; machina.configure(ConfigSource<MachinaConfig>(env));
        ModelConfig config;
        if (config_env && *config_env) config = load_model_config(config_env);
        else {
            config.modality = Modality::Llm; config.backend = "open_rknpu2"; config.path = model_env; config.context_length = 1024; config.threads = 4;
            LlmParams params; params.system_prompt = "Jawab singkat dan jelas."; params.thinking_mode = "disabled"; params.sampler.mode = "standard"; params.sampler.temperature = 0.35f; params.sampler.top_p = 0.90f; params.sampler.top_k = 30; params.sampler.min_p = 0.05f; params.sampler.penalty_last_n = 64; params.sampler.penalty_repeat = 1.1f; params.sampler.seed = 42; config.llm = params;
            auto& npu = config.backend_options("open_rknpu2"); npu["prefill_chunk_tokens"] = int64_t{128}; npu["prefill_lanes"] = int64_t{1}; npu["compute_threads"] = int64_t{4}; npu["npu_core_mask"] = int64_t{7}; npu["cpu_affinity_mask"] = int64_t{0xf0}; npu["autotune_enabled"] = false; npu["attention_tile_tokens"] = int64_t{512};
        }
        if (config.backend != "open_rknpu2" && config.backend != "auto") { std::cerr << "Config backend is not open_rknpu2: " << config.backend << '\n'; return 2; }
        if (context_override) { config.context_length = context_override; config.backend_options("open_rknpu2")["context_tokens"] = static_cast<int64_t>(context_override); }
        if (!fs::exists(config.path)) { std::cerr << "Model path does not exist: " << config.path << '\n'; return 2; }
        ChatInput chat; ChatMessage user; user.role = "user"; user.content = "Sebutkan satu warna."; chat.messages.push_back(std::move(user));
        GenerateRequest request; request.input = std::move(chat); request.options.max_tokens = 24; request.options.collect_metrics = true;
        const auto result = machina.generate(ConfigSource<ModelConfig>(config), request);
        if (!result.ok() || !result.value.as_text()) { std::cerr << "Inference failed: " << operation_status_name(result.status) << " - " << result.error_message << '\n'; return 1; }
        if (result.value.as_text()->text.empty()) { std::cerr << "Inference returned empty text\n"; return 1; }
        std::cout << "Output: " << result.value.as_text()->text << '\n' << "PASS: machina produced output via open_rknpu2 driver\n"; return 0;
    } catch (const std::exception& error) { std::cerr << "Smoke test exception: " << error.what() << '\n'; return 1; }
}
