#include "machina/machina.hpp"
#include <nlohmann/json.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::machina;
using Json = nlohmann::json;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error("machina_openai_api_tests gagal: " + reason);
}

struct HttpRequest {
    std::string headers;
    std::string body;
};

class LocalMockServer {
public:
    using Handler = std::function<void(int client_fd, const HttpRequest&)>;

    explicit LocalMockServer(Handler handler) : handler_(std::move(handler)) {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        check(listen_fd_ >= 0, "socket()");
        int opt = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        check(::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "bind()");
        socklen_t len = sizeof(addr);
        check(::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0, "getsockname()");
        port_ = ntohs(addr.sin_port);
        check(::listen(listen_fd_, 8) == 0, "listen()");
        thread_ = std::thread([this] { serve(); });
    }

    ~LocalMockServer() {
        stop_.store(true);
        ::shutdown(listen_fd_, SHUT_RDWR);
        ::close(listen_fd_);
        if (thread_.joinable()) thread_.join();
    }

    std::string base_url() const {
        return "http://127.0.0.1:" + std::to_string(port_) + "/v1";
    }

    static bool send_all(int fd, const std::string& data) {
        size_t sent = 0;
        while (sent < data.size()) {
            const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

private:
    static HttpRequest read_request(int fd) {
        std::string buf;
        char chunk[4096];
        size_t header_end = std::string::npos;
        size_t content_length = 0;
        while (true) {
            const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
            if (n <= 0) break;
            buf.append(chunk, static_cast<size_t>(n));
            if (header_end == std::string::npos) {
                header_end = buf.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    const std::string hdrs = buf.substr(0, header_end);
                    std::string lower = hdrs;
                    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    const auto pos = lower.find("content-length:");
                    if (pos != std::string::npos) {
                        const auto eol = lower.find("\r\n", pos);
                        content_length = static_cast<size_t>(std::stoul(hdrs.substr(pos + 15, eol - (pos + 15))));
                    }
                }
            }
            if (header_end != std::string::npos && buf.size() >= header_end + 4 + content_length) break;
        }
        if (header_end == std::string::npos) return {buf, ""};
        return {buf.substr(0, header_end), buf.substr(header_end + 4, content_length)};
    }

    void serve() {
        while (!stop_.load()) {
            sockaddr_in peer{};
            socklen_t len = sizeof(peer);
            const int client = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&peer), &len);
            if (client < 0) break;
            HttpRequest req = read_request(client);
            if (handler_) handler_(client, req);
            ::shutdown(client, SHUT_RDWR);
            ::close(client);
        }
    }

    int listen_fd_ = -1;
    uint16_t port_ = 0;
    std::atomic<bool> stop_{false};
    Handler handler_;
    std::thread thread_;
};

ModelConfig make_cfg(const std::string& base_url, bool stream, const std::string& key_env = "SIM_TEST_API_KEY") {
    ModelConfig cfg;
    cfg.modality = Modality::Llm;
    cfg.backend = "openai_api";
    cfg.path = "test-large-model";
    cfg.context_length = 16384;
    auto& opts = cfg.backend_options("openai_api");
    opts["base_url"] = base_url;
    opts["api_key_env"] = key_env;
    opts["require_api_key"] = !key_env.empty();
    opts["stream"] = stream;
    opts["include_usage"] = true;
    opts["app_title"] = std::string("Simulacrum");
    opts["timeout_ms"] = int64_t{10000};
    return cfg;
}

void test_config_validation() {
    Machina engine;
    MachinaConfig env;
    env.execution_mode = ExecutionMode::Sequential;
    env.max_concurrency = 1;
    engine.configure(ConfigSource<MachinaConfig>(env));

    // Missing env var should fail cleanly.
    ::unsetenv("SIM_MISSING_KEY_XYZ");
    ModelConfig missing = make_cfg("https://example.invalid/v1", true, "SIM_MISSING_KEY_XYZ");
    GenerateRequest req;
    req.input = TextInput{"halo", {}, {}};
    auto r = engine.generate(ConfigSource<ModelConfig>(missing), req);
    check(!r.ok() && r.status == OperationStatus::ErrorInvalidConfig, "missing api key must fail");

    // Unknown option should fail cleanly.
    ModelConfig bad_opt = make_cfg("http://127.0.0.1:9/v1", true, "");
    bad_opt.backend_options("openai_api")["bogus_option"] = true;
    auto r2 = engine.generate(ConfigSource<ModelConfig>(bad_opt), req);
    check(!r2.ok() && r2.status == OperationStatus::ErrorInvalidConfig, "unknown option must fail");

    // Bad URL scheme should fail cleanly.
    ModelConfig bad_url = make_cfg("ftp://example.com/v1", true, "");
    auto r3 = engine.generate(ConfigSource<ModelConfig>(bad_url), req);
    check(!r3.ok() && r3.status == OperationStatus::ErrorInvalidConfig, "bad URL scheme must fail");

    engine.shutdown();
    std::cout << "PASS config validation\n";
}

void test_sse_stream_and_non_stream() {
    ::setenv("SIM_TEST_API_KEY", "sk-test-secret-999", 1);
    std::string seen_headers;
    Json seen_body;

    LocalMockServer server([&](int fd, const HttpRequest& req) {
        seen_headers = req.headers;
        seen_body = Json::parse(req.body);
        if (seen_body.value("stream", false)) {
            const std::string sse =
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
                "data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"pikir dulu\"}}]}\n\n"
                "data: {\"choices\":[{\"delta\":{\"content\":\"{\\\"type\\\":\\\"public\\\",\"}}]}\n\n"
                "data: {\"choices\":[{\"delta\":{\"content\":\"\\\"text\\\":\\\"Halo API!\\\"}\"}}]}\n\n"
                "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":42,\"prompt_tokens_details\":{\"cached_tokens\":10}}}\n\n"
                "data: [DONE]\n\n";
            LocalMockServer::send_all(fd, sse);
        } else {
            const Json resp = {
                {"choices", {{{"message", {{"role", "assistant"}, {"content", "Jawaban non-stream"}}},
                              {"finish_reason", "stop"}}}},
                {"usage", {{"prompt_tokens", 17}}}
            };
            const std::string body = resp.dump();
            LocalMockServer::send_all(fd,
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        }
    });

    Machina engine;
    MachinaConfig env;
    env.execution_mode = ExecutionMode::Sequential;
    env.max_concurrency = 1;
    engine.configure(ConfigSource<MachinaConfig>(env));

    // 1. SSE streaming
    {
        auto cfg = make_cfg(server.base_url(), true);
        GenerateRequest req;
        ChatInput chat;
        ChatMessage msg;
        msg.role = "user";
        msg.content = "halo";
        chat.messages.push_back(std::move(msg));
        req.input = chat;
        req.options.collect_metrics = true;
        int deltas = 0;
        size_t prompt_tok = 0, reused_tok = 0;
        req.on_event = [&](const GenerateEvent& ev) {
            if (ev.kind == EventKind::TextDelta) ++deltas;
            if (auto* p = std::get_if<PromptReadyData>(&ev.payload)) {
                prompt_tok = p->prompt_tokens;
                reused_tok = p->reused_tokens;
            }
        };
        auto res = engine.generate(ConfigSource<ModelConfig>(cfg), req);
        check(res.ok(), "SSE generate: " + res.error_message);
        const auto* txt = res.value.as_text();
        check(txt && txt->text == R"({"type":"public","text":"Halo API!"})", "SSE text: " + (txt ? txt->text : ""));
        check(txt->reasoning == "pikir dulu", "SSE reasoning");
        check(res.value.finish_reason == FinishReason::EOG, "SSE finish reason");
        check(deltas >= 2 && prompt_tok == 42 && reused_tok == 10, "SSE deltas & usage");
        check(seen_headers.find("Authorization: Bearer sk-test-secret-999") != std::string::npos, "Bearer header");
        check(seen_headers.find("X-Title: Simulacrum") != std::string::npos, "X-Title header");
        check(seen_body.at("model") == "test-large-model", "model field");
    }

    // 2. Non-streaming JSON
    {
        auto cfg = make_cfg(server.base_url(), false);
        GenerateRequest req;
        req.input = TextInput{"tes", {}, {}};
        auto res = engine.generate(ConfigSource<ModelConfig>(cfg), req);
        check(res.ok(), "non-stream generate: " + res.error_message);
        const auto* txt = res.value.as_text();
        check(txt && txt->text == "Jawaban non-stream" && res.value.finish_reason == FinishReason::EOG,
              "non-stream text");
        check(res.value.metrics.prompt_tokens == 17, "non-stream prompt_tokens");
    }

    engine.shutdown();
    std::cout << "PASS SSE streaming & non-streaming\n";
}

void test_native_tool_calls_bridge() {
    ::setenv("SIM_TEST_API_KEY", "sk-tool-key", 1);
    Json seen_tools;
    LocalMockServer server([&](int fd, const HttpRequest& req) {
        const auto body = Json::parse(req.body);
        seen_tools = body.value("tools", Json::array());
        const std::string sse =
            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
            "data: {\"choices\":[{\"delta\":{\"content\":\"  \"}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"choose_focus\",\"arguments\":\"{\\\"first\\\":1,\"}}]}}]}\n\n"
            "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"\\\"second\\\":0,\\\"topic\\\":\\\"Anggrek\\\"}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
            "data: [DONE]\n\n";
        LocalMockServer::send_all(fd, sse);
    });

    Machina engine;
    auto cfg = make_cfg(server.base_url(), true);
    GenerateRequest req;
    ChatInput chat;
    ChatMessage msg;
    msg.role = "user";
    msg.content = "Pilih fokus";
    chat.messages.push_back(std::move(msg));
    chat.tools.push_back({"choose_focus", "Pilih catatan",
        R"({"type":"object","properties":{"first":{"type":"integer"},"second":{"type":"integer"},"topic":{"type":"string"}},"required":["first","second","topic"]})"});
    req.input = chat;
    auto res = engine.generate(ConfigSource<ModelConfig>(cfg), req);
    check(res.ok(), "tool call generate: " + res.error_message);
    const auto* txt = res.value.as_text();
    check(txt && res.value.finish_reason == FinishReason::EOG, "tool call finish reason");
    check(txt->text.find("<tool_call>") != std::string::npos &&
          txt->text.find("</tool_call>") != std::string::npos, "missing <tool_call> wrapper: " + txt->text);
    const auto start = txt->text.find("<tool_call>") + 11;
    const auto end = txt->text.find("</tool_call>");
    const auto env = Json::parse(txt->text.substr(start, end - start));
    check(env.at("name") == "choose_focus" && env.at("arguments").at("first") == 1 &&
          env.at("arguments").at("topic") == "Anggrek", "bridged tool call payload");
    check(seen_tools.is_array() && seen_tools.size() == 1 &&
          seen_tools[0].at("function").at("name") == "choose_focus", "tools sent to API");
    engine.shutdown();
    std::cout << "PASS native tool_calls bridge\n";
}

void test_abort_and_http_error() {
    ::setenv("SIM_TEST_API_KEY", "sk-super-secret-do-not-leak", 1);

    // 1. Cooperative abort mid-stream
    {
        LocalMockServer server([](int fd, const HttpRequest&) {
            LocalMockServer::send_all(fd,
                "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n"
                "data: {\"choices\":[{\"delta\":{\"content\":\"awal\"}}]}\n\n");
            for (int i = 0; i < 40; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (!LocalMockServer::send_all(fd, "data: {\"choices\":[{\"delta\":{\"content\":\"x\"}}]}\n\n"))
                    break;
            }
        });
        Machina engine;
        auto cfg = make_cfg(server.base_url(), true);
        GenerateRequest req;
        req.input = TextInput{"panjang", {}, {}};
        req.abort_signal = std::make_shared<std::atomic<bool>>(false);
        req.on_event = [&](const GenerateEvent& ev) {
            if (ev.kind == EventKind::TextDelta) req.abort_signal->store(true);
        };
        const auto t0 = std::chrono::steady_clock::now();
        auto res = engine.generate(ConfigSource<ModelConfig>(cfg), req);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        check(res.ok() && res.value.finish_reason == FinishReason::Cancelled, "abort finish reason");
        check(elapsed < 1500, "abort took too long: " + std::to_string(elapsed) + "ms");
        engine.shutdown();
    }

    // 2. HTTP 401 error without leaking API key
    {
        LocalMockServer server([](int fd, const HttpRequest&) {
            const std::string body = R"({"error":{"message":"Invalid API key"}})";
            LocalMockServer::send_all(fd,
                "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        });
        Machina engine;
        auto cfg = make_cfg(server.base_url(), true);
        GenerateRequest req;
        req.input = TextInput{"halo", {}, {}};
        auto res = engine.generate(ConfigSource<ModelConfig>(cfg), req);
        check(!res.ok(), "HTTP 401 must fail");
        check(res.error_message.find("HTTP 401") != std::string::npos &&
              res.error_message.find("Invalid API key") != std::string::npos,
              "HTTP 401 message: " + res.error_message);
        check(res.error_message.find("sk-super-secret") == std::string::npos,
              "API key leaked in error message");
        engine.shutdown();
    }

    std::cout << "PASS cooperative abort & HTTP error handling\n";
}

} // namespace

int main() try {
    test_config_validation();
    test_sse_stream_and_non_stream();
    test_native_tool_calls_bridge();
    test_abort_and_http_error();
    std::cout << "PASS machina_openai_api_tests\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
