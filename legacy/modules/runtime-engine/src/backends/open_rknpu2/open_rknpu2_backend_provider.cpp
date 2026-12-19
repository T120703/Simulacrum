#include "backends/open_rknpu2/open_rknpu2_backend_provider.hpp"

#include "open_rknpu2_c.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>

namespace simulacrum::engine {
namespace {

std::string take_last_error() {
    char* raw = rknpu2_last_error();
    if (!raw) return "open_rknpu2 returned no error details";
    std::string message(raw);
    rknpu2_result_free(raw);
    return message;
}

struct CallbackContext {
    std::string* output = nullptr;
    std::string* reasoning = nullptr;
    const GenerationRequest* request = nullptr;
    const std::atomic<bool>* runtime_abort = nullptr;
    const std::atomic<bool>* secondary_abort = nullptr;
    bool stream = false;
    bool strip_thinking = false;
    bool in_thinking = false;
    std::string pending;
    bool callback_failed = false;
};

void emit_piece(CallbackContext& context, std::string_view piece, bool reasoning) {
    if (piece.empty()) return;
    auto& destination = reasoning ? *context.reasoning : *context.output;
    destination.append(piece);
    if (!context.stream) return;
    const auto& callback = reasoning ? context.request->on_reasoning : context.request->on_token;
    if (callback) callback(std::string(piece));
}

size_t delimiter_prefix_suffix(std::string_view text, std::string_view delimiter) {
    const size_t limit = std::min(text.size(), delimiter.size() - 1);
    for (size_t length = limit; length > 0; --length) {
        if (text.substr(text.size() - length) == delimiter.substr(0, length)) return length;
    }
    return 0;
}

void process_piece(CallbackContext& context, std::string_view piece) {
    if (!context.strip_thinking) {
        emit_piece(context, piece, false);
        return;
    }
    context.pending.append(piece);
    while (!context.pending.empty()) {
        const std::string_view marker = context.in_thinking ? "</think>" : "<think>";
        const size_t found = context.pending.find(marker);
        if (found != std::string::npos) {
            emit_piece(context, std::string_view(context.pending).substr(0, found), context.in_thinking);
            context.pending.erase(0, found + marker.size());
            context.in_thinking = !context.in_thinking;
            continue;
        }
        const size_t keep = delimiter_prefix_suffix(context.pending, marker);
        const size_t flush = context.pending.size() - keep;
        emit_piece(context, std::string_view(context.pending).substr(0, flush), context.in_thinking);
        context.pending.erase(0, flush);
        break;
    }
}

int receive_token(const char* bytes, size_t length, void* user_data) noexcept {
    auto* context = static_cast<CallbackContext*>(user_data);
    if (!context || !context->output || !context->request) return 0;
    if (!bytes && length != 0) return 0;
    if (length == 0) return 1;
    if ((context->runtime_abort && context->runtime_abort->load(std::memory_order_relaxed)) ||
        (context->secondary_abort && context->secondary_abort->load(std::memory_order_relaxed)) ||
        (context->request->abort_signal &&
         context->request->abort_signal->load(std::memory_order_relaxed))) return 0;
    try {
        const std::string_view piece(bytes, length);
        process_piece(*context, piece);
        return 1;
    } catch (...) {
        context->callback_failed = true;
        return 0;
    }
}

bool is_aborted(const GenerationRequest& request, const std::atomic<bool>* runtime_abort,
                const std::atomic<bool>* secondary_abort) {
    return (runtime_abort && runtime_abort->load(std::memory_order_relaxed)) ||
           (secondary_abort && secondary_abort->load(std::memory_order_relaxed)) ||
           (request.abort_signal && request.abort_signal->load(std::memory_order_relaxed));
}

} // namespace

struct OpenRknpu2BackendProvider::ModelHandle {
    explicit ModelHandle(Rknpu2Engine* value) : handle(value) {}
    ~ModelHandle() { if (handle) rknpu2_engine_free(handle); }

    Rknpu2Engine* handle = nullptr;
    mutable std::mutex generation_mutex;
    std::atomic<size_t> active{0};
    std::atomic<int64_t> last_used_ns{std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count()};
};

OperationStatus OpenRknpu2BackendProvider::initialize(const EngineConfig&, std::string&) {
    std::lock_guard<std::mutex> lock(mutex_);
    initialized_ = true;
    return OperationStatus::Success;
}

void OpenRknpu2BackendProvider::update_config(const EngineConfig&) {}

void OpenRknpu2BackendProvider::shutdown() {
    std::unordered_map<std::string, std::shared_ptr<ModelHandle>> models;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_ && models_.empty()) return;
        initialized_ = false;
        models.swap(models_);
    }
}

std::vector<ResidentModelInfo> OpenRknpu2BackendProvider::resident_models() const {
    std::vector<ResidentModelInfo> result;
    std::lock_guard<std::mutex> lock(mutex_);
    result.reserve(models_.size());
    for (const auto& [path, model] : models_) {
        const auto last_used = std::chrono::steady_clock::time_point(std::chrono::nanoseconds(
            model->last_used_ns.load(std::memory_order_relaxed)));
        result.push_back(ResidentModelInfo{path, ModelModality::Llm,
            model->active.load(std::memory_order_relaxed) != 0, last_used, 0});
    }
    return result;
}

void OpenRknpu2BackendProvider::evict_idle_model(const std::string& model_key) {
    std::shared_ptr<ModelHandle> evicted;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = models_.find(model_key);
        if (it == models_.end() || it->second->active.load(std::memory_order_relaxed) != 0) return;
        evicted = std::move(it->second);
        models_.erase(it);
    }
}

std::shared_ptr<OpenRknpu2BackendProvider::ModelHandle>
OpenRknpu2BackendProvider::get_or_load(const LlmConfig& config,
                                       OperationStatus& status, std::string& error) {
    const auto& rust = config.open_rknpu2;
    const std::string& model_path = config.model.path;
    const uint32_t context_tokens = config.resolved_open_rknpu2_context_tokens();
    if (model_path.empty()) {
        status = OperationStatus::ErrorInvalidConfig;
        error = "LlmConfig.model.path kosong untuk backend open_rknpu2";
        return {};
    }
    std::ostringstream identity_builder;
    identity_builder << model_path << "#open_rknpu2:" << context_tokens << ':'
        << rust.prefill_chunk_tokens << ':' << rust.prefill_lanes << ':'
        << rust.compute_threads << ':' << rust.npu_core_mask << ':'
        << rust.cpu_affinity_mask << ':' << rust.autotune_enabled << ':'
        << rust.tuning_cache_path << ':' << rust.attention_tile_tokens;
    const std::string identity = identity_builder.str();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) {
            status = OperationStatus::ErrorNotReady;
            error = "Backend open_rknpu2 belum diinisialisasi";
            return {};
        }
        if (auto it = models_.find(identity); it != models_.end()) {
            it->second->last_used_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
            status = OperationStatus::Success;
            return it->second;
        }
    }

    std::error_code ec;
    if (!std::filesystem::exists(model_path, ec) || ec) {
        status = OperationStatus::ErrorModelNotFound;
        error = "Model open_rknpu2 tidak ditemukan: " + model_path;
        return {};
    }
    const std::string extension = std::filesystem::path(model_path).extension().string();
    if (!std::filesystem::is_directory(model_path, ec) && extension != ".rkopen") {
        status = OperationStatus::ErrorInvalidConfig;
        error = "Backend open_rknpu2 mengharapkan direktori model atau file .rkopen: " + model_path;
        return {};
    }

    // Serializing create prevents two concurrent requests from loading the
    // same large NPU model twice.
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto it = models_.find(identity); it != models_.end()) {
        status = OperationStatus::Success;
        return it->second;
    }
    const std::string tune_cache = rust.tuning_cache_path;
    const Rknpu2EngineOptions options{
        context_tokens, rust.prefill_chunk_tokens, rust.prefill_lanes,
        rust.compute_threads, rust.npu_core_mask, rust.cpu_affinity_mask,
        static_cast<uint8_t>(rust.autotune_enabled),
        tune_cache.empty() ? nullptr : tune_cache.c_str(), rust.attention_tile_tokens};
    Rknpu2Engine* raw = rknpu2_engine_create_with_options(model_path.c_str(), &options);
    if (!raw) {
        status = OperationStatus::ErrorModelLoadFailed;
        error = take_last_error();
        return {};
    }
    auto model = std::make_shared<ModelHandle>(raw);
    models_.emplace(identity, model);
    status = OperationStatus::Success;
    return model;
}

Result<GenerationResult> OpenRknpu2BackendProvider::generate_with_config(
    const LlmConfig& config, const std::string&, const GenerationRequest& request,
    bool stream, const std::atomic<bool>* runtime_abort,
    const std::atomic<bool>* secondary_abort) {
    if (request.max_tokens < 0) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
                                                "max_tokens harus >= 0");
    }
    if (config.sampler.mode != "standard" && config.sampler.mode != "greedy") {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig,
            "Backend open_rknpu2 hanya mendukung sampler.mode standard atau greedy; mode '" +
            config.sampler.mode + "' belum didukung");
    }
    if (request.prompt.empty() && request.messages.empty()) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidInput,
            "Prompt open_rknpu2 tidak boleh kosong");
    }
    if (request.prompt.find('\0') != std::string::npos ||
        std::any_of(request.stop_strings.begin(), request.stop_strings.end(),
                    [](const std::string& value) { return value.find('\0') != std::string::npos; })) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidInput,
            "Prompt dan stop string tidak boleh mengandung NUL untuk C ABI");
    }

    OperationStatus status;
    std::string error;
    auto model = get_or_load(config, status, error);
    if (!model) return Result<GenerationResult>::error(status, std::move(error));

    model->active.fetch_add(1, std::memory_order_relaxed);
    struct ActiveGuard {
        std::shared_ptr<ModelHandle> model;
        ~ActiveGuard() {
            model->last_used_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
            model->active.fetch_sub(1, std::memory_order_relaxed);
        }
    } active{model};
    std::lock_guard<std::mutex> generation_lock(model->generation_mutex);

    GenerationResult result;
    CallbackContext callback{&result.text, &result.reasoning_text, &request,
                             runtime_abort, secondary_abort, stream,
                             request.strip_thinking, false, {}, false};
    nlohmann::json messages = nlohmann::json::array();
    for (const auto& message : request.messages) {
        nlohmann::json item = {
            {"role", message.role}, {"content", message.content},
        };
        if (!message.reasoning_content.empty()) item["reasoning_content"] = message.reasoning_content;
        if (!message.tool_name.empty()) item["name"] = message.tool_name;
        if (!message.tool_call_id.empty()) item["tool_call_id"] = message.tool_call_id;
        if (!message.tool_calls.empty()) {
            item["tool_calls"] = nlohmann::json::array();
            for (const auto& call : message.tool_calls) {
                auto arguments = nlohmann::json::parse(call.arguments, nullptr, false);
                if (arguments.is_discarded()) arguments = call.arguments;
                item["tool_calls"].push_back({
                    {"id", call.id}, {"type", "function"},
                    {"function", {{"name", call.name}, {"arguments", std::move(arguments)}}},
                });
            }
        }
        messages.push_back(std::move(item));
    }
    nlohmann::json tools = nlohmann::json::array();
    if (request.tool_choice != "none") {
        for (const auto& tool : request.tools) {
            auto parameters = nlohmann::json::parse(tool.parameters, nullptr, false);
            if (parameters.is_discarded()) parameters = nlohmann::json::object();
            tools.push_back({{"type", "function"}, {"function", {
                {"name", tool.name}, {"description", tool.description},
                {"parameters", std::move(parameters)},
            }}});
        }
    }
    const std::string messages_json = messages.empty() ? std::string{} : messages.dump();
    const std::string tools_json = tools.empty() ? std::string{} : tools.dump();
    bool enable_thinking = config.thinking_mode != "disabled";
    if (auto it = request.chat_template_kwargs.find("enable_thinking");
        it != request.chat_template_kwargs.end()) {
        enable_thinking = it->second == "true" || it->second == "1";
    }
    std::vector<const char*> stop_strings;
    stop_strings.reserve(request.stop_strings.size());
    for (const auto& stop : request.stop_strings) stop_strings.push_back(stop.c_str());
    const Rknpu2GenerationOptions options{
        static_cast<size_t>(request.max_tokens),
        config.sampler.mode == "greedy" ? 0.0f :
            request.temperature_override.value_or(config.sampler.temperature),
        request.top_p_override.value_or(config.sampler.top_p),
        static_cast<size_t>(std::max(0, request.top_k_override.value_or(config.sampler.top_k))),
        config.sampler.min_p,
        static_cast<size_t>(std::max(0, config.sampler.penalty_last_n)),
        config.sampler.penalty_repeat,
        config.sampler.penalty_present,
        config.sampler.penalty_freq,
        config.sampler.seed,
        stop_strings.data(), stop_strings.size(),
        messages_json.empty() ? nullptr : messages_json.c_str(),
        tools_json.empty() ? nullptr : tools_json.c_str(),
        static_cast<uint8_t>(enable_thinking)};
    const int code = rknpu2_generate_stream_with_options(model->handle, request.prompt.c_str(),
        &options, receive_token, &callback);
    if (!callback.pending.empty()) {
        try { emit_piece(callback, callback.pending, callback.in_thinking); }
        catch (...) { callback.callback_failed = true; }
        callback.pending.clear();
    }
    if (callback.callback_failed) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInternal,
            "Callback token runtime melempar exception");
    }
    if (code < 0) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInternal, take_last_error());
    }
    if (code == 1 || is_aborted(request, runtime_abort, secondary_abort)) {
        result.finish_reason = FinishReason::Cancelled;
    } else {
        result.finish_reason = FinishReason::Unknown;
    }
    result.success = true;
    return Result<GenerationResult>::success(std::move(result));
}

Result<GenerationResult> OpenRknpu2BackendProvider::generate(
    const std::string& config_path, const std::string& session_id,
    const GenerationRequest& request, const EngineConfig&, bool stream, bool,
    const std::atomic<bool>* runtime_abort) {
    try {
        return generate_with_config(load_llm_config(config_path), session_id,
                                    request, stream, runtime_abort, nullptr);
    } catch (const std::exception& e) {
        return Result<GenerationResult>::error(OperationStatus::ErrorInvalidConfig, e.what());
    }
}

Result<GenerationResult> OpenRknpu2BackendProvider::generate(
    const LlmConfig& config, const std::string& session_id,
    const GenerationRequest& request, const EngineConfig&, bool stream, bool,
    const std::atomic<bool>* runtime_abort) {
    return generate_with_config(config, session_id, request, stream, runtime_abort, nullptr);
}

void OpenRknpu2BackendProvider::generate_multi_sequence(
    const LlmConfig& base_config, const std::string& session_id,
    const std::vector<MultiSeqSlotInput>& inputs, const EngineConfig& engine_cfg,
    bool stream, bool, bool fail_fast, std::vector<BatchGenerationResult::Item>& out_items,
    const std::shared_ptr<std::atomic<bool>>& batch_abort,
    const std::atomic<bool>* runtime_abort) {
    for (const auto& input : inputs) {
        if (input.input_index >= out_items.size()) continue;
        auto& item = out_items[input.input_index];
        item.input_index = input.input_index;
        if ((batch_abort && batch_abort->load(std::memory_order_relaxed)) ||
            (runtime_abort && runtime_abort->load(std::memory_order_relaxed))) {
            item.status = OperationStatus::Success;
            item.generation.finish_reason = FinishReason::Cancelled;
            item.generation.success = true;
            continue;
        }
        if (!input.request) {
            item.status = OperationStatus::ErrorInvalidInput;
            item.error_message = "Request batch null";
            continue;
        }
        auto generated = generate_with_config(
            input.item_config.model.path.empty() ? base_config : input.item_config,
            session_id, *input.request, stream, runtime_abort, batch_abort.get());
        if (generated) item.generation = std::move(generated.value);
        else {
            item.status = generated.status;
            item.error_message = std::move(generated.error_message);
            if (fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
        }
    }
}

void OpenRknpu2BackendProvider::preload(const std::string& config_path, const EngineConfig&) {
    try { preload(load_llm_config(config_path), {}, EngineConfig{}); }
    catch (...) {}
}

void OpenRknpu2BackendProvider::preload(const LlmConfig& config, const std::string&,
                                        const EngineConfig&) {
    OperationStatus status;
    std::string error;
    (void)get_or_load(config, status, error);
}

} // namespace simulacrum::engine
