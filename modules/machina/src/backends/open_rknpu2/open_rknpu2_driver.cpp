#include "backends/open_rknpu2/open_rknpu2_driver.hpp"

#include "open_rknpu2_c.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>

namespace simulacrum::machina {
namespace {
struct ParsedRknpu2Options {
    uint32_t context_tokens = 0;
    uint32_t prefill_chunk_tokens = 128;
    uint32_t prefill_lanes = 1;
    uint32_t compute_threads = 0;
    uint32_t npu_core_mask = 7;
    uint64_t cpu_affinity_mask = 0xf0;
    bool autotune_enabled = true;
    std::string tuning_cache_path;
    uint32_t attention_tile_tokens = 512;
};

std::string take_last_error() {
    char* raw = rknpu2_last_error();
    if (!raw) return "open_rknpu2 returned no error details";
    std::string message(raw);
    rknpu2_result_free(raw);
    return message;
}

bool read_uint32(OptionView opts, const char* key, uint32_t fallback,
                 uint32_t& out, std::string& error) {
    const auto* value = opts.find(key);
    if (!value) { out = fallback; return true; }
    const auto* integer = std::get_if<int64_t>(value);
    if (!integer || *integer < 0 || static_cast<uint64_t>(*integer) > std::numeric_limits<uint32_t>::max()) {
        error = std::string("open_rknpu2 option '") + key + "' must be a uint32 integer";
        return false;
    }
    out = static_cast<uint32_t>(*integer);
    return true;
}

bool read_uint64(OptionView opts, const char* key, uint64_t fallback,
                 uint64_t& out, std::string& error) {
    const auto* value = opts.find(key);
    if (!value) { out = fallback; return true; }
    const auto* integer = std::get_if<int64_t>(value);
    if (!integer || *integer < 0) {
        error = std::string("open_rknpu2 option '") + key + "' must be a non-negative integer";
        return false;
    }
    out = static_cast<uint64_t>(*integer);
    return true;
}

bool read_bool(OptionView opts, const char* key, bool fallback,
               bool& out, std::string& error) {
    const auto* value = opts.find(key);
    if (!value) { out = fallback; return true; }
    const auto* boolean = std::get_if<bool>(value);
    if (!boolean) { error = std::string("open_rknpu2 option '") + key + "' must be boolean"; return false; }
    out = *boolean;
    return true;
}

bool read_string(OptionView opts, const char* key, std::string& out, std::string& error) {
    const auto* value = opts.find(key);
    if (!value) { out.clear(); return true; }
    const auto* string = std::get_if<std::string>(value);
    if (!string || string->find('\0') != std::string::npos) {
        error = std::string("open_rknpu2 option '") + key + "' must be a valid string without NUL";
        return false;
    }
    out = *string;
    return true;
}

OperationStatus parse_options(Modality modality, OptionView opts, ParsedRknpu2Options& out,
                              std::string& error) {
    if (modality != Modality::Llm) {
        error = "open_rknpu2 supports only the llm modality";
        return OperationStatus::ErrorUnsupportedModality;
    }
    static const std::unordered_set<std::string> allowed{
        "context_tokens", "prefill_chunk_tokens", "prefill_lanes", "compute_threads",
        "npu_core_mask", "cpu_affinity_mask", "autotune_enabled", "tuning_cache_path",
        "attention_tile_tokens"};
    if (const auto* raw = opts.raw()) {
        for (const auto& entry : *raw) {
            if (allowed.count(entry.first) == 0) {
                error = "Unknown open_rknpu2 option: '" + entry.first + "'";
                return OperationStatus::ErrorInvalidConfig;
            }
        }
    }
    if (!read_uint32(opts, "context_tokens", 0, out.context_tokens, error) ||
        !read_uint32(opts, "prefill_chunk_tokens", 128, out.prefill_chunk_tokens, error) ||
        !read_uint32(opts, "prefill_lanes", 1, out.prefill_lanes, error) ||
        !read_uint32(opts, "compute_threads", 0, out.compute_threads, error) ||
        !read_uint32(opts, "npu_core_mask", 7, out.npu_core_mask, error) ||
        !read_uint64(opts, "cpu_affinity_mask", 0xf0, out.cpu_affinity_mask, error) ||
        !read_bool(opts, "autotune_enabled", true, out.autotune_enabled, error) ||
        !read_string(opts, "tuning_cache_path", out.tuning_cache_path, error) ||
        !read_uint32(opts, "attention_tile_tokens", 512, out.attention_tile_tokens, error))
        return OperationStatus::ErrorInvalidConfig;
    if (out.prefill_chunk_tokens == 0) { error = "prefill_chunk_tokens must be > 0"; return OperationStatus::ErrorInvalidConfig; }
    if (opts.has("compute_threads") && out.compute_threads == 0) { error = "compute_threads must be > 0"; return OperationStatus::ErrorInvalidConfig; }
    if (out.prefill_lanes < 1 || out.prefill_lanes > 2) { error = "prefill_lanes must be 1 or 2"; return OperationStatus::ErrorInvalidConfig; }
    if (out.npu_core_mask == 0 || out.npu_core_mask > 7) { error = "npu_core_mask must be in range 1..7"; return OperationStatus::ErrorInvalidConfig; }
    if (out.attention_tile_tokens == 0) { error = "attention_tile_tokens must be > 0"; return OperationStatus::ErrorInvalidConfig; }
    return OperationStatus::Success;
}

int receive_token(const char* bytes, size_t length, void* user_data) noexcept {
    auto* sink = static_cast<IEventSink*>(user_data);
    if (!sink || (!bytes && length != 0) || sink->is_aborted()) return 0;
    if (length == 0) return 1;
    try {
        GenerateEvent event;
        event.kind = EventKind::TextDelta;
        event.modality = Modality::Llm;
        event.payload = TextDeltaData{std::string_view(bytes, length), -1};
        return sink->emit(event) ? 1 : 0;
    } catch (...) { return 0; }
}

class OpenRknpu2Instance final : public IModelInstance {
public:
    OpenRknpu2Instance(Rknpu2Engine* engine, std::string model_id, uint32_t context)
        : engine_(engine), model_id_(std::move(model_id)), context_(context) {}
    ~OpenRknpu2Instance() override { if (engine_) rknpu2_engine_free(engine_); }
    Modality modality() const override { return Modality::Llm; }
    std::string backend_name() const override { return "open_rknpu2"; }
    ModelCapabilities capabilities() const override {
        ModelCapabilities caps;
        caps.streaming_output = true;
        caps.sampler_modes = {"standard", "greedy"};
        return caps;
    }
    std::string model_id() const override { return model_id_; }
    uint32_t context_size() const override { return context_; }

    OperationStatus execute(const PreparedRequest& request, IEventSink& sink, std::string& error) override {
        if (!engine_) { error = "open_rknpu2 instance is not ready"; return OperationStatus::ErrorNotReady; }
        if (request.is_aborted() || sink.is_aborted()) return OperationStatus::Success;
        std::string prompt, messages_json, tools_json;
        bool thinking = request.model_config.llm_params().thinking_mode != "disabled";
        if (const auto* text = std::get_if<TextInput>(&request.input)) {
            prompt = text->render();
            if (prompt.empty() || prompt.find('\0') != std::string::npos) {
                error = "open_rknpu2 prompt must be non-empty and contain no NUL";
                return OperationStatus::ErrorInvalidInput;
            }
        } else if (const auto* chat = std::get_if<ChatInput>(&request.input)) {
            if (chat->messages.empty()) { error = "ChatInput messages must not be empty"; return OperationStatus::ErrorInvalidInput; }
            nlohmann::json messages = nlohmann::json::array();
            for (const auto& message : chat->messages) {
                if (message.role.find('\0') != std::string::npos || message.content.find('\0') != std::string::npos ||
                    message.reasoning_content.find('\0') != std::string::npos || message.tool_name.find('\0') != std::string::npos ||
                    message.tool_call_id.find('\0') != std::string::npos) {
                    error = "ChatMessage fields must not contain NUL";
                    return OperationStatus::ErrorInvalidInput;
                }
                nlohmann::json item{{"role", message.role}, {"content", message.content}};
                if (!message.reasoning_content.empty()) item["reasoning_content"] = message.reasoning_content;
                if (!message.tool_name.empty()) item["name"] = message.tool_name;
                if (!message.tool_call_id.empty()) item["tool_call_id"] = message.tool_call_id;
                if (!message.tool_calls.empty()) {
                    item["tool_calls"] = nlohmann::json::array();
                    for (const auto& call : message.tool_calls) {
                        auto args = nlohmann::json::parse(call.arguments, nullptr, false);
                        if (args.is_discarded()) args = call.arguments;
                        item["tool_calls"].push_back({{"id", call.id}, {"type", "function"},
                            {"function", {{"name", call.name}, {"arguments", std::move(args)}}}});
                    }
                }
                messages.push_back(std::move(item));
            }
            messages_json = messages.dump();
            if (chat->tool_choice != "none" && !chat->tools.empty()) {
                nlohmann::json tools = nlohmann::json::array();
                for (const auto& tool : chat->tools) {
                    auto parameters = nlohmann::json::parse(tool.parameters, nullptr, false);
                    if (parameters.is_discarded()) parameters = nlohmann::json::object();
                    tools.push_back({{"type", "function"}, {"function", {{"name", tool.name},
                        {"description", tool.description}, {"parameters", std::move(parameters)}}}});
                }
                tools_json = tools.dump();
            }
            const auto it = chat->chat_template_kwargs.find("enable_thinking");
            if (it != chat->chat_template_kwargs.end()) thinking = it->second == "true" || it->second == "1";
        } else {
            error = "open_rknpu2 LLM requires TextInput or ChatInput";
            return OperationStatus::ErrorInvalidInput;
        }
        if (request.options.max_tokens == 0) {
            GenerateEvent event;
            event.kind = EventKind::Completed;
            event.modality = Modality::Llm;
            event.payload = CompletedData{FinishReason::Length, {}};
            sink.emit(event);
            return OperationStatus::Success;
        }
        const SamplerParams sampler = request.resolved_sampler();
        const Rknpu2GenerationOptions options{
            static_cast<size_t>(std::max<int32_t>(0, request.options.max_tokens)),
            sampler.mode == "greedy" ? 0.0f : sampler.temperature,
            sampler.top_p,
            static_cast<size_t>(std::max<int32_t>(0, sampler.top_k)),
            sampler.min_p,
            static_cast<size_t>(std::max<int32_t>(0, sampler.penalty_last_n)),
            sampler.penalty_repeat, sampler.penalty_present, sampler.penalty_freq,
            static_cast<uint64_t>(sampler.seed), nullptr, 0,
            messages_json.empty() ? nullptr : messages_json.c_str(),
            tools_json.empty() ? nullptr : tools_json.c_str(), static_cast<uint8_t>(thinking ? 1 : 0)};
        const int status = rknpu2_generate_stream_with_options(engine_, prompt.c_str(), &options, receive_token, &sink);
        if (status < 0) { error = take_last_error(); return OperationStatus::ErrorInternal; }
        return OperationStatus::Success;
    }
private:
    Rknpu2Engine* engine_ = nullptr;
    std::string model_id_;
    uint32_t context_ = 0;
};
} // namespace

OperationStatus OpenRknpu2Driver::initialize(OptionView, bool verbose, std::string&) {
    std::lock_guard<std::mutex> lock(mutex_);
    initialized_ = true;
    verbose_ = verbose;
    return OperationStatus::Success;
}
void OpenRknpu2Driver::update_options(OptionView, bool verbose) { std::lock_guard<std::mutex> lock(mutex_); verbose_ = verbose; }
void OpenRknpu2Driver::shutdown() { std::lock_guard<std::mutex> lock(mutex_); initialized_ = false; }
OperationStatus OpenRknpu2Driver::validate_model_options(Modality modality, OptionView options, std::string& error) const {
    ParsedRknpu2Options parsed;
    return parse_options(modality, options, parsed, error);
}
Result<std::unique_ptr<IModelInstance>> OpenRknpu2Driver::load_model(
    const ModelConfig& config, OptionView options, const MachinaConfig&) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorNotReady, "open_rknpu2 driver is not initialized");
    }
    ParsedRknpu2Options parsed;
    std::string error;
    const auto validation = parse_options(config.modality, options, parsed, error);
    if (validation != OperationStatus::Success) return Result<std::unique_ptr<IModelInstance>>::error(validation, std::move(error));
    if (config.path.empty() || config.path.find('\0') != std::string::npos)
        return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorInvalidConfig, "Model path is empty or invalid for open_rknpu2");
    std::error_code ec;
    if (!std::filesystem::exists(config.path, ec) || ec)
        return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelNotFound, "open_rknpu2 model not found: " + config.path);
    const auto extension = std::filesystem::path(config.path).extension().string();
    if (!std::filesystem::is_directory(config.path, ec) && extension != ".rkopen")
        return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorInvalidConfig, "open_rknpu2 expects a model directory or .rkopen file: " + config.path);
    const uint32_t context = parsed.context_tokens != 0 ? parsed.context_tokens : config.context_length;
    const uint32_t threads = parsed.compute_threads != 0 ? parsed.compute_threads : (config.threads > 0 ? static_cast<uint32_t>(config.threads) : 4u);
    const Rknpu2EngineOptions engine_options{context, parsed.prefill_chunk_tokens, parsed.prefill_lanes, threads,
        parsed.npu_core_mask, parsed.cpu_affinity_mask, static_cast<uint8_t>(parsed.autotune_enabled ? 1 : 0),
        parsed.tuning_cache_path.empty() ? nullptr : parsed.tuning_cache_path.c_str(), parsed.attention_tile_tokens};
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorShutdown, "open_rknpu2 driver shut down during load");
    Rknpu2Engine* engine = rknpu2_engine_create_with_options(config.path.c_str(), &engine_options);
    if (!engine) return Result<std::unique_ptr<IModelInstance>>::error(OperationStatus::ErrorModelLoadFailed, take_last_error());
    return Result<std::unique_ptr<IModelInstance>>::success(std::make_unique<OpenRknpu2Instance>(engine, config.path, context));
}

} // namespace simulacrum::machina
