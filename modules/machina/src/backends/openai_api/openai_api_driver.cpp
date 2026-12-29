#include "backends/openai_api/openai_api_driver.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace simulacrum::machina {
namespace {
using Json = nlohmann::json;

struct ParsedApiOptions {
    std::string base_url = "https://api.openai.com/v1";
    std::string chat_path = "/chat/completions";
    std::string api_key_env = "OPENAI_API_KEY";
    std::string model;
    std::string http_referer;
    std::string app_title;
    std::string ca_bundle;
    std::string reasoning_effort;
    bool stream = true;
    bool include_usage = true;
    bool send_seed = false;
    bool send_parallel_tool_calls = false;
    bool has_require_api_key = false;
    bool require_api_key = true;
    int64_t connect_timeout_ms = 10000;
    int64_t timeout_ms = 120000;
};

void ensure_curl_global_init() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

bool is_localhost_url(const std::string& url) {
    return url.rfind("http://127.0.0.1", 0) == 0 ||
           url.rfind("http://localhost", 0) == 0 ||
           url.rfind("http://[::1]", 0) == 0;
}

bool read_string_opt(OptionView opts, const char* key, std::string& out,
                     bool& present, std::string& error) {
    present = false;
    const auto* value = opts.find(key);
    if (!value) return true;
    const auto* str = std::get_if<std::string>(value);
    if (!str || str->find('\0') != std::string::npos) {
        error = std::string("openai_api option '") + key + "' must be a valid string without NUL";
        return false;
    }
    present = true;
    out = *str;
    return true;
}

bool read_bool_opt(OptionView opts, const char* key, bool& out,
                   bool& present, std::string& error) {
    present = false;
    const auto* value = opts.find(key);
    if (!value) return true;
    const auto* b = std::get_if<bool>(value);
    if (!b) {
        error = std::string("openai_api option '") + key + "' must be a boolean";
        return false;
    }
    present = true;
    out = *b;
    return true;
}

bool read_int64_opt(OptionView opts, const char* key, int64_t& out,
                    std::string& error) {
    const auto* value = opts.find(key);
    if (!value) return true;
    const auto* n = std::get_if<int64_t>(value);
    if (!n || *n <= 0) {
        error = std::string("openai_api option '") + key + "' must be a positive integer";
        return false;
    }
    out = *n;
    return true;
}

OperationStatus parse_options(Modality modality, OptionView opts, ParsedApiOptions& out,
                              std::string& error) {
    if (modality != Modality::Llm) {
        error = "openai_api supports only the llm modality";
        return OperationStatus::ErrorUnsupportedModality;
    }
    static const std::unordered_set<std::string> allowed{
        "base_url", "chat_path", "api_key_env", "require_api_key", "model",
        "stream", "include_usage", "send_seed", "send_parallel_tool_calls",
        "reasoning_effort", "connect_timeout_ms", "timeout_ms",
        "http_referer", "app_title", "ca_bundle"
    };
    if (const auto* raw = opts.raw()) {
        for (const auto& entry : *raw) {
            if (allowed.count(entry.first) == 0) {
                error = "Unknown openai_api option: '" + entry.first + "'";
                return OperationStatus::ErrorInvalidConfig;
            }
        }
    }
    bool present = false;
    if (!read_string_opt(opts, "base_url", out.base_url, present, error) ||
        !read_string_opt(opts, "chat_path", out.chat_path, present, error) ||
        !read_string_opt(opts, "api_key_env", out.api_key_env, present, error) ||
        !read_string_opt(opts, "model", out.model, present, error) ||
        !read_string_opt(opts, "http_referer", out.http_referer, present, error) ||
        !read_string_opt(opts, "app_title", out.app_title, present, error) ||
        !read_string_opt(opts, "ca_bundle", out.ca_bundle, present, error) ||
        !read_string_opt(opts, "reasoning_effort", out.reasoning_effort, present, error) ||
        !read_bool_opt(opts, "stream", out.stream, present, error) ||
        !read_bool_opt(opts, "include_usage", out.include_usage, present, error) ||
        !read_bool_opt(opts, "send_seed", out.send_seed, present, error) ||
        !read_bool_opt(opts, "send_parallel_tool_calls", out.send_parallel_tool_calls, present, error) ||
        !read_bool_opt(opts, "require_api_key", out.require_api_key, out.has_require_api_key, error) ||
        !read_int64_opt(opts, "connect_timeout_ms", out.connect_timeout_ms, error) ||
        !read_int64_opt(opts, "timeout_ms", out.timeout_ms, error)) {
        return OperationStatus::ErrorInvalidConfig;
    }
    if (out.base_url.rfind("http://", 0) != 0 && out.base_url.rfind("https://", 0) != 0) {
        error = "openai_api option 'base_url' must start with http:// or https://";
        return OperationStatus::ErrorInvalidConfig;
    }
    if (out.chat_path.empty() || out.chat_path.front() != '/') {
        error = "openai_api option 'chat_path' must start with '/'";
        return OperationStatus::ErrorInvalidConfig;
    }
    if (!out.has_require_api_key) {
        out.require_api_key = !out.api_key_env.empty() && !is_localhost_url(out.base_url);
    }
    return OperationStatus::Success;
}

std::string build_endpoint_url(const std::string& base_url, const std::string& chat_path) {
    std::string base = base_url;
    while (!base.empty() && base.back() == '/') base.pop_back();
    return base + chat_path;
}

FinishReason map_finish_reason(const std::string& reason) {
    if (reason == "stop" || reason == "tool_calls" || reason == "function_call") return FinishReason::EOG;
    if (reason == "length") return FinishReason::Length;
    return FinishReason::Unknown;
}

struct AccumulatedToolCall {
    std::string name;
    std::string arguments;
};

struct StreamState {
    const PreparedRequest* request = nullptr;
    IEventSink* sink = nullptr;
    bool stream_mode = true;
    std::string raw_body;
    std::string line_buffer;
    bool aborted = false;
    bool done_received = false;
    bool saw_text = false;
    bool saw_non_ws_text = false;
    bool has_finish = false;
    FinishReason finish_reason = FinishReason::Unknown;
    size_t prompt_tokens = 0;
    size_t cached_tokens = 0;
    bool has_usage = false;
    std::map<int, AccumulatedToolCall> tool_calls;
    std::string parse_error;

    bool is_aborted() const {
        return aborted || (request && request->is_aborted()) || (sink && sink->is_aborted());
    }

    void emit_text(std::string_view piece) {
        if (piece.empty() || is_aborted()) return;
        saw_text = true;
        if (piece.find_first_not_of(" \t\r\n") != std::string_view::npos) saw_non_ws_text = true;
        GenerateEvent ev;
        ev.kind = EventKind::TextDelta;
        ev.modality = Modality::Llm;
        ev.payload = TextDeltaData{piece, -1};
        if (!sink->emit(ev)) aborted = true;
    }

    void emit_reasoning(std::string_view piece) {
        if (piece.empty() || is_aborted()) return;
        GenerateEvent ev;
        ev.kind = EventKind::ReasoningDelta;
        ev.modality = Modality::Llm;
        ev.payload = ReasoningDeltaData{piece};
        if (!sink->emit(ev)) aborted = true;
    }

    void record_usage(const Json& usage) {
        if (!usage.is_object()) return;
        if (usage.contains("prompt_tokens") && usage["prompt_tokens"].is_number_unsigned()) {
            prompt_tokens = usage["prompt_tokens"].get<size_t>();
            has_usage = true;
        }
        if (usage.contains("prompt_tokens_details") && usage["prompt_tokens_details"].is_object()) {
            const auto& details = usage["prompt_tokens_details"];
            if (details.contains("cached_tokens") && details["cached_tokens"].is_number_unsigned())
                cached_tokens = details["cached_tokens"].get<size_t>();
        }
    }

    void handle_sse_json(const Json& obj) {
        if (!obj.is_object()) return;
        if (obj.contains("error") && obj["error"].is_object()) {
            parse_error = obj["error"].value("message", std::string("API returned error event"));
            aborted = true;
            return;
        }
        if (obj.contains("usage")) record_usage(obj["usage"]);
        if (!obj.contains("choices") || !obj["choices"].is_array() || obj["choices"].empty()) return;
        const auto& choice = obj["choices"][0];
        if (!choice.is_object()) return;

        if (choice.contains("delta") && choice["delta"].is_object()) {
            const auto& delta = choice["delta"];
            if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                emit_reasoning(delta["reasoning_content"].get_ref<const std::string&>());
            } else if (delta.contains("reasoning") && delta["reasoning"].is_string()) {
                emit_reasoning(delta["reasoning"].get_ref<const std::string&>());
            }
            if (delta.contains("content") && delta["content"].is_string()) {
                emit_text(delta["content"].get_ref<const std::string&>());
            }
            if (delta.contains("tool_calls") && delta["tool_calls"].is_array()) {
                for (const auto& tc : delta["tool_calls"]) {
                    if (!tc.is_object()) continue;
                    const int idx = tc.value("index", 0);
                    auto& acc = tool_calls[idx];
                    if (tc.contains("function") && tc["function"].is_object()) {
                        const auto& fn = tc["function"];
                        if (fn.contains("name") && fn["name"].is_string())
                            acc.name += fn["name"].get_ref<const std::string&>();
                        if (fn.contains("arguments")) {
                            if (fn["arguments"].is_string())
                                acc.arguments += fn["arguments"].get_ref<const std::string&>();
                            else if (fn["arguments"].is_object())
                                acc.arguments = fn["arguments"].dump();
                        }
                    }
                }
            }
        }
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
            finish_reason = map_finish_reason(choice["finish_reason"].get_ref<const std::string&>());
            has_finish = true;
        }
    }

    void process_sse_line(std::string line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ':') return;
        constexpr std::string_view kDataPrefix = "data:";
        if (line.rfind(kDataPrefix, 0) != 0) return;
        std::string payload = line.substr(kDataPrefix.size());
        const size_t first = payload.find_first_not_of(" \t");
        if (first == std::string::npos) return;
        payload = payload.substr(first);
        if (payload == "[DONE]") {
            done_received = true;
            return;
        }
        auto parsed = Json::parse(payload, nullptr, false);
        if (!parsed.is_discarded()) handle_sse_json(parsed);
    }

    void flush_tool_calls_as_envelope() {
        if (tool_calls.empty() || is_aborted()) return;
        // Bridge OpenAI native tool_calls to Machina's <tool_call> text contract
        // so simulacrum-agent routing & spontaneous validators work seamlessly.
        const auto& first_call = tool_calls.begin()->second;
        if (first_call.name.empty()) return;
        Json args = Json::parse(first_call.arguments, nullptr, false);
        if (args.is_discarded()) args = Json::object();
        Json envelope{{"name", first_call.name}, {"arguments", std::move(args)}};
        const std::string wrapped = "<tool_call>" + envelope.dump() + "</tool_call>";
        emit_text(wrapped);
    }
};

size_t curl_write_callback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* st = static_cast<StreamState*>(userdata);
    const size_t total = size * nmemb;
    if (!st) return 0;
    if (st->is_aborted()) return 0;
    if (total == 0) return 0;

    if (!st->stream_mode) {
        st->raw_body.append(ptr, total);
        return total;
    }

    // Keep raw prefix for HTTP error diagnostics if the server returns non-SSE JSON error.
    if (st->raw_body.size() < 8192) {
        const size_t keep = std::min(total, 8192 - st->raw_body.size());
        st->raw_body.append(ptr, keep);
    }
    st->line_buffer.append(ptr, total);
    size_t pos = 0;
    while ((pos = st->line_buffer.find('\n')) != std::string::npos) {
        std::string line = st->line_buffer.substr(0, pos);
        st->line_buffer.erase(0, pos + 1);
        st->process_sse_line(std::move(line));
        if (st->is_aborted()) return 0;
    }
    return total;
}

int curl_xferinfo_callback(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* st = static_cast<StreamState*>(clientp);
    return (st && st->is_aborted()) ? 1 : 0;
}

std::string extract_http_error(long http_code, const std::string& body) {
    std::string detail;
    auto parsed = Json::parse(body, nullptr, false);
    if (parsed.is_array() && !parsed.empty() && parsed[0].is_object()) {
        parsed = parsed[0];
    }
    if (parsed.is_object()) {
        if (parsed.contains("error") && parsed["error"].is_object()) {
            detail = parsed["error"].value("message", std::string{});
        } else if (parsed.contains("message") && parsed["message"].is_string()) {
            detail = parsed["message"].get<std::string>();
        }
    }
    if (detail.empty() && !body.empty()) {
        detail = body.substr(0, std::min<size_t>(body.size(), 256));
    }
    std::string msg = "openai_api HTTP " + std::to_string(http_code);
    if (!detail.empty()) msg += ": " + detail;
    return msg;
}

class OpenAiApiInstance final : public IModelInstance {
public:
    OpenAiApiInstance(ParsedApiOptions opts, std::string model_name, uint32_t context)
        : opts_(std::move(opts)), model_name_(std::move(model_name)), context_(context),
          endpoint_url_(build_endpoint_url(opts_.base_url, opts_.chat_path)) {}

    Modality modality() const override { return Modality::Llm; }
    std::string backend_name() const override { return "openai_api"; }
    ModelCapabilities capabilities() const override {
        ModelCapabilities caps;
        caps.streaming_output = true;
        caps.sampler_modes = {"standard", "greedy"};
        return caps;
    }
    std::string model_id() const override { return model_name_; }
    uint32_t context_size() const override { return context_; }

    OperationStatus execute(const PreparedRequest& request, IEventSink& sink,
                            std::string& error) override {
        if (request.is_aborted() || sink.is_aborted()) return OperationStatus::Success;

        if (request.options.max_tokens == 0) {
            GenerateEvent ev;
            ev.kind = EventKind::Completed;
            ev.modality = Modality::Llm;
            ev.payload = CompletedData{FinishReason::Length, {}};
            sink.emit(ev);
            return OperationStatus::Success;
        }

        std::string api_key;
        if (!opts_.api_key_env.empty()) {
            if (const char* env_val = std::getenv(opts_.api_key_env.c_str())) {
                api_key = env_val;
            }
        }
        if (opts_.require_api_key && api_key.empty()) {
            error = "openai_api requires environment variable '" + opts_.api_key_env + "' to be set";
            return OperationStatus::ErrorInvalidConfig;
        }

        Json payload;
        payload["model"] = model_name_;
        payload["stream"] = opts_.stream;
        if (opts_.stream && opts_.include_usage) {
            payload["stream_options"] = Json{{"include_usage", true}};
        }

        Json messages = Json::array();
        if (const auto* text = std::get_if<TextInput>(&request.input)) {
            const std::string rendered = text->render();
            if (rendered.empty() || rendered.find('\0') != std::string::npos) {
                error = "openai_api prompt must be non-empty and contain no NUL";
                return OperationStatus::ErrorInvalidInput;
            }
            messages.push_back({{"role", "user"}, {"content", rendered}});
        } else if (const auto* chat = std::get_if<ChatInput>(&request.input)) {
            if (chat->messages.empty()) {
                error = "ChatInput messages must not be empty";
                return OperationStatus::ErrorInvalidInput;
            }
            for (const auto& message : chat->messages) {
                if (message.role.find('\0') != std::string::npos ||
                    message.content.find('\0') != std::string::npos ||
                    message.tool_name.find('\0') != std::string::npos ||
                    message.tool_call_id.find('\0') != std::string::npos) {
                    error = "ChatMessage fields must not contain NUL";
                    return OperationStatus::ErrorInvalidInput;
                }
                Json item{{"role", message.role}, {"content", message.content}};
                if (!message.tool_name.empty()) item["name"] = message.tool_name;
                if (!message.tool_call_id.empty()) item["tool_call_id"] = message.tool_call_id;
                if (!message.tool_calls.empty()) {
                    item["tool_calls"] = Json::array();
                    for (const auto& call : message.tool_calls) {
                        item["tool_calls"].push_back({
                            {"id", call.id},
                            {"type", "function"},
                            {"function", {{"name", call.name}, {"arguments", call.arguments}}}
                        });
                    }
                }
                messages.push_back(std::move(item));
            }
            if (chat->tool_choice != "none" && !chat->tools.empty()) {
                Json tools = Json::array();
                for (const auto& tool : chat->tools) {
                    auto parameters = Json::parse(tool.parameters, nullptr, false);
                    if (parameters.is_discarded() || !parameters.is_object())
                        parameters = Json::object();
                    tools.push_back({
                        {"type", "function"},
                        {"function", {
                            {"name", tool.name},
                            {"description", tool.description},
                            {"parameters", std::move(parameters)}
                        }}
                    });
                }
                payload["tools"] = std::move(tools);
                if (!chat->tool_choice.empty()) payload["tool_choice"] = chat->tool_choice;
                if (opts_.send_parallel_tool_calls && !chat->parallel_tool_calls)
                    payload["parallel_tool_calls"] = false;
            }
        } else {
            error = "openai_api LLM requires TextInput or ChatInput";
            return OperationStatus::ErrorInvalidInput;
        }
        payload["messages"] = std::move(messages);

        if (request.options.max_tokens > 0) {
            payload["max_tokens"] = request.options.max_tokens;
        }
        if (!opts_.reasoning_effort.empty()) {
            payload["reasoning_effort"] = opts_.reasoning_effort;
        }
        const SamplerParams sampler = request.resolved_sampler();
        payload["temperature"] = sampler.mode == "greedy" ? 0.0f : sampler.temperature;
        if (sampler.mode != "greedy") {
            payload["top_p"] = sampler.top_p;
        }
        if (opts_.send_seed) {
            payload["seed"] = sampler.seed;
        }
        if (!request.options.stop_strings.empty()) {
            payload["stop"] = request.options.stop_strings;
        }

        const std::string body_str = payload.dump();

        CURL* curl = curl_easy_init();
        if (!curl) {
            error = "openai_api failed to initialize libcurl handle";
            return OperationStatus::ErrorInternal;
        }
        struct CurlGuard {
            CURL* handle = nullptr;
            curl_slist* headers = nullptr;
            ~CurlGuard() {
                if (headers) curl_slist_free_all(headers);
                if (handle) curl_easy_cleanup(handle);
            }
        } guard{curl, nullptr};

        guard.headers = curl_slist_append(guard.headers, "Content-Type: application/json");
        if (opts_.stream) {
            guard.headers = curl_slist_append(guard.headers, "Accept: text/event-stream");
        } else {
            guard.headers = curl_slist_append(guard.headers, "Accept: application/json");
        }
        if (!api_key.empty()) {
            const std::string auth = "Authorization: Bearer " + api_key;
            guard.headers = curl_slist_append(guard.headers, auth.c_str());
        }
        if (!opts_.http_referer.empty()) {
            const std::string ref = "HTTP-Referer: " + opts_.http_referer;
            guard.headers = curl_slist_append(guard.headers, ref.c_str());
        }
        if (!opts_.app_title.empty()) {
            const std::string title = "X-Title: " + opts_.app_title;
            guard.headers = curl_slist_append(guard.headers, title.c_str());
        }

        StreamState st;
        st.request = &request;
        st.sink = &sink;
        st.stream_mode = opts_.stream;

        char errbuf[CURL_ERROR_SIZE] = {};
        curl_easy_setopt(curl, CURLOPT_URL, endpoint_url_.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, guard.headers);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body_str.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body_str.size()));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_callback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_xferinfo_callback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(opts_.connect_timeout_ms));
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, static_cast<long>(opts_.timeout_ms));
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
        if (!opts_.ca_bundle.empty()) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, opts_.ca_bundle.c_str());
        }

        const CURLcode rc = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

        if (st.is_aborted() && st.parse_error.empty()) {
            return OperationStatus::Success;
        }
        if (!st.parse_error.empty()) {
            error = "openai_api error: " + st.parse_error;
            return OperationStatus::ErrorInternal;
        }
        if (rc != CURLE_OK) {
            const std::string curl_msg = errbuf[0] != '\0' ? std::string(errbuf) : std::string(curl_easy_strerror(rc));
            error = "openai_api transport error: " + curl_msg;
            return rc == CURLE_OPERATION_TIMEDOUT ? OperationStatus::ErrorTimeout : OperationStatus::ErrorInternal;
        }
        if (http_code < 200 || http_code >= 300) {
            error = extract_http_error(http_code, st.raw_body);
            return OperationStatus::ErrorInternal;
        }

        if (opts_.stream) {
            if (!st.line_buffer.empty()) {
                st.process_sse_line(std::move(st.line_buffer));
                st.line_buffer.clear();
            }
            if (!st.parse_error.empty()) {
                error = "openai_api error: " + st.parse_error;
                return OperationStatus::ErrorInternal;
            }
            // Fallback: some proxies ignore stream=true and return a single JSON object.
            if (!st.saw_text && st.tool_calls.empty() && !st.done_received) {
                auto single = Json::parse(st.raw_body, nullptr, false);
                if (single.is_object() && single.contains("choices")) {
                    parse_non_stream_response(single, st);
                }
            }
        } else {
            auto parsed = Json::parse(st.raw_body, nullptr, false);
            if (!parsed.is_object()) {
                error = "openai_api returned invalid JSON response";
                return OperationStatus::ErrorInternal;
            }
            if (parsed.contains("error") && parsed["error"].is_object()) {
                error = extract_http_error(http_code, st.raw_body);
                return OperationStatus::ErrorInternal;
            }
            parse_non_stream_response(parsed, st);
        }

        if (!st.saw_non_ws_text && !st.tool_calls.empty()) {
            st.flush_tool_calls_as_envelope();
        }

        if (st.has_usage && !st.is_aborted()) {
            GenerateEvent ev;
            ev.kind = EventKind::PromptReady;
            ev.modality = Modality::Llm;
            ev.payload = PromptReadyData{st.prompt_tokens, st.cached_tokens};
            sink.emit(ev);
        }
        if (st.has_finish && !st.is_aborted()) {
            GenerateEvent ev;
            ev.kind = EventKind::Completed;
            ev.modality = Modality::Llm;
            ev.payload = CompletedData{st.finish_reason, {}};
            sink.emit(ev);
        }
        return OperationStatus::Success;
    }

private:
    static void parse_non_stream_response(const Json& obj, StreamState& st) {
        if (obj.contains("usage")) st.record_usage(obj["usage"]);
        if (!obj.contains("choices") || !obj["choices"].is_array() || obj["choices"].empty()) return;
        const auto& choice = obj["choices"][0];
        if (!choice.is_object()) return;
        if (choice.contains("message") && choice["message"].is_object()) {
            const auto& msg = choice["message"];
            if (msg.contains("reasoning_content") && msg["reasoning_content"].is_string()) {
                st.emit_reasoning(msg["reasoning_content"].get_ref<const std::string&>());
            } else if (msg.contains("reasoning") && msg["reasoning"].is_string()) {
                st.emit_reasoning(msg["reasoning"].get_ref<const std::string&>());
            }
            if (msg.contains("content") && msg["content"].is_string()) {
                st.emit_text(msg["content"].get_ref<const std::string&>());
            }
            if (msg.contains("tool_calls") && msg["tool_calls"].is_array()) {
                int idx = 0;
                for (const auto& tc : msg["tool_calls"]) {
                    if (!tc.is_object() || !tc.contains("function") || !tc["function"].is_object()) continue;
                    const auto& fn = tc["function"];
                    AccumulatedToolCall call;
                    call.name = fn.value("name", std::string{});
                    if (fn.contains("arguments")) {
                        call.arguments = fn["arguments"].is_string()
                            ? fn["arguments"].get<std::string>()
                            : fn["arguments"].dump();
                    }
                    st.tool_calls[idx++] = std::move(call);
                }
            }
        }
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
            st.finish_reason = map_finish_reason(choice["finish_reason"].get_ref<const std::string&>());
            st.has_finish = true;
        }
    }

    ParsedApiOptions opts_;
    std::string model_name_;
    uint32_t context_ = 0;
    std::string endpoint_url_;
};
} // namespace

OperationStatus OpenAiApiDriver::initialize(OptionView, bool verbose, std::string&) {
    ensure_curl_global_init();
    std::lock_guard<std::mutex> lock(mutex_);
    initialized_ = true;
    verbose_ = verbose;
    return OperationStatus::Success;
}

void OpenAiApiDriver::update_options(OptionView, bool verbose) {
    std::lock_guard<std::mutex> lock(mutex_);
    verbose_ = verbose;
}

void OpenAiApiDriver::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    initialized_ = false;
}

OperationStatus OpenAiApiDriver::validate_model_options(Modality modality, OptionView model_opts,
                                                        std::string& err_out) const {
    ParsedApiOptions parsed;
    return parse_options(modality, model_opts, parsed, err_out);
}

Result<std::unique_ptr<IModelInstance>> OpenAiApiDriver::load_model(
    const ModelConfig& cfg, OptionView backend_model_opts, const MachinaConfig&) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!initialized_) {
            return Result<std::unique_ptr<IModelInstance>>::error(
                OperationStatus::ErrorNotReady, "openai_api driver is not initialized");
        }
    }
    ParsedApiOptions parsed;
    std::string error;
    const auto validation = parse_options(cfg.modality, backend_model_opts, parsed, error);
    if (validation != OperationStatus::Success) {
        return Result<std::unique_ptr<IModelInstance>>::error(validation, std::move(error));
    }
    const std::string model_name = !parsed.model.empty() ? parsed.model : cfg.path;
    if (model_name.empty() || model_name.find('\0') != std::string::npos) {
        return Result<std::unique_ptr<IModelInstance>>::error(
            OperationStatus::ErrorInvalidConfig, "openai_api requires a non-empty model name in 'path' or 'backends.openai_api.model'");
    }
    if (parsed.require_api_key && !parsed.api_key_env.empty()) {
        const char* env_val = std::getenv(parsed.api_key_env.c_str());
        if (!env_val || env_val[0] == '\0') {
            return Result<std::unique_ptr<IModelInstance>>::error(
                OperationStatus::ErrorInvalidConfig,
                "openai_api requires environment variable '" + parsed.api_key_env + "' to be set");
        }
    }
    const uint32_t context = cfg.context_length > 0 ? cfg.context_length : 8192u;
    return Result<std::unique_ptr<IModelInstance>>::success(
        std::make_unique<OpenAiApiInstance>(std::move(parsed), model_name, context));
}

} // namespace simulacrum::machina
