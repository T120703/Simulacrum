#include "nexus/mcp/mcp_bridge.hpp"

#include <chrono>
#include <condition_variable>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

using namespace simulacrum::nexus;
namespace {
std::string self_executable;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string resolve_self_executable(const char* argv0) {
#if defined(__linux__)
    std::error_code ec;
    const auto resolved = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !resolved.empty()) return resolved.string();
#endif
    if (argv0 && *argv0) {
        std::error_code ec;
        const auto absolute = std::filesystem::absolute(argv0, ec);
        if (!ec) return absolute.string();
    }
    return {};
}

int run_mock_mcp_server() {
    auto transport = create_stdio_transport(StdioTransportConfig{FramingMode::Ndjson});
    McpServerConfig config;
    config.server_name = "mock-stdio-mcp";
    config.server_version = "0.1.0";
    McpServerBridge server(transport, config);
    server.set_tool_handlers(
        [] {
            return std::vector<ToolDescriptor>{{"echo_upper", "uppercase text", Json::object(), RiskTier::ReadOnly},
                                               {"trigger_update", "send update", Json::object(), RiskTier::ReadOnly}};
        },
        [&server](const std::string& name, const Json& args) {
            if (name == "echo_upper") {
                auto text = args.value("text", std::string{});
                for (char& ch : text) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                return Result<Json>::success(Json(text));
            }
            if (name == "trigger_update") {
                const auto uri = args.value("uri", std::string("app://status"));
                (void)server.notify_resource_updated(uri);
                return Result<Json>::success(Json{{"updated", uri}});
            }
            return Result<Json>::failure(NexusStatus::NotFound, "unknown tool");
        });
    server.set_resource_handlers(
        [] { return std::vector<ResourceDescriptor>{{"app://status", "status", "current status", "application/json", true}}; },
        [](const std::string& uri) {
            if (uri != "app://status") return Result<IoEnvelope>::failure(NexusStatus::NotFound, "unknown URI");
            IoEnvelope envelope;
            envelope.payload = Json{{"healthy", true}, {"mode", "stdio"}};
            return Result<IoEnvelope>::success(std::move(envelope));
        });
    if (!server.start()) return 2;
    while (server.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    server.stop();
    return 0;
}

void scenario_in_process(bool async_dispatch) {
    auto pair = create_in_process_transport_pair(InProcessConfig{256, async_dispatch});
    McpServerBridge server(pair.endpoint_side);
    server.set_tool_handlers(
        [] {
            return std::vector<ToolDescriptor>{{"sum", "sum", Json::object(), RiskTier::ReadOnly},
                                               {"native", "native MCP result", Json::object(), RiskTier::ReadOnly}};
        },
        [](const std::string& name, const Json& args) {
            if (name == "native") {
                return Result<Json>::success(Json{{"content", Json::array({Json{{"type", "text"}, {"text", "native-result"}}})},
                                                  {"isError", false}});
            }
            if (name == "sum") return Result<Json>::success(args);
            return Result<Json>::failure(NexusStatus::NotFound, "unknown tool");
        });
    server.set_resource_handlers([] { return std::vector<ResourceDescriptor>{{"file:///x", "x", "", "text/plain", true}}; },
        [](const std::string&) { IoEnvelope e; e.payload = std::string("resource"); return Result<IoEnvelope>::success(std::move(e)); });
    require(server.start().ok(), "server start");
    McpClientConfig client_config;
    client_config.endpoint_id = "mcp.local";
    client_config.request_timeout_ms = 2000;
    McpClientBridge client(pair.host_side, client_config);
    std::mutex mutex; std::condition_variable cv; std::vector<IoEnvelope> notifications;
    client.set_notification_handler([&](IoEnvelope&& envelope) {
        std::lock_guard<std::mutex> lock(mutex);
        notifications.push_back(std::move(envelope));
        cv.notify_all();
    });
    auto caps = client.connect_and_discover();
    require(caps && caps.value.tools.size() == 2 && caps.value.resources.size() == 1, "discovery");
    require(caps.value.display_name == "simulacrum" && caps.value.resources.front().subscribable,
            "server identity and resource subscription capability");
    require(client.call_tool("sum", Json{{"n", 3}}).ok(), "tool invocation");
    auto native = client.call_tool("native", Json::object());
    require(native && native.value["content"][0]["text"] == "native-result", "preserve MCP-native tool result");
    auto missing = client.call_tool("missing", Json::object());
    require(!missing && missing.status == NexusStatus::ProtocolError, "JSON-RPC tool error");
    require(client.read_resource("file:///x").ok(), "resource read");
    require(client.subscribe_resource("file:///x").ok(), "resource subscription");
    require(server.notify_resource_updated("file:///x").ok(), "resource update notification");
    require(server.notify_tools_changed().ok(), "tools list notification");
    {
        std::unique_lock<std::mutex> lock(mutex);
        require(cv.wait_for(lock, std::chrono::seconds(2), [&] { return notifications.size() == 2; }), "forward notifications");
    }
    require(notifications[0].source_endpoint == "mcp.local" &&
            notifications[0].method == methods::kResourcesUpdated &&
            notifications[1].method == methods::kToolsListChanged,
            "notification method and source mapping");
    client.disconnect(); server.stop();
}
void scenario_subprocess() {
    SubprocessTransportConfig config;
    config.command = self_executable;
    config.args = {"--mcp-server"};
    config.framing = FramingMode::Ndjson;
    auto child = create_subprocess_stdio_transport(config);
    McpClientConfig client_config;
    client_config.endpoint_id = "mcp.subprocess";
    client_config.client_name = "test-client";
    client_config.client_version = "1";
    client_config.request_timeout_ms = 3000;
    McpClientBridge client(child, client_config);
    std::mutex mutex; std::condition_variable cv; bool received = false;
    client.set_notification_handler([&](IoEnvelope&& e) {
        if (e.method == methods::kResourcesUpdated) {
            std::lock_guard<std::mutex> lock(mutex); received = true; cv.notify_all();
        }
    });
    auto caps = client.connect_and_discover();
    require(caps && caps.value.display_name == "mock-stdio-mcp" &&
            caps.value.tools.size() == 2 && caps.value.resources.size() == 1,
            "subprocess MCP handshake and discovery");
    auto upper = client.call_tool("echo_upper", Json{{"text", "nexus mcp"}});
    require(upper && upper.value["content"][0]["text"].get<std::string>().find("NEXUS MCP") != std::string::npos,
            "subprocess MCP tool call");
    auto resource = client.read_resource("app://status");
    require(resource && std::get<Json>(resource.value.payload)["contents"][0]["text"].get<std::string>().find("healthy") != std::string::npos,
            "subprocess MCP resource read");
    require(client.subscribe_resource("app://status").ok(), "subprocess resource subscribe");
    require(client.call_tool("trigger_update", Json{{"uri", "app://status"}}).ok(), "subprocess notification trigger");
    { std::unique_lock<std::mutex> lock(mutex); require(cv.wait_for(lock, std::chrono::seconds(3), [&] { return received; }), "subprocess resource notification"); }
    client.disconnect();
}
void scenario_timeout() {
    auto pair = create_in_process_transport_pair(InProcessConfig{32, true});
    McpServerBridge server(pair.endpoint_side);
    server.set_tool_handlers(
        [] { return std::vector<ToolDescriptor>{{"slow", "slow", Json::object(), RiskTier::ReadOnly}}; },
        [](const std::string&, const Json&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            return Result<Json>::success(Json::object());
        });
    require(server.start().ok(), "timeout server start");
    McpClientConfig client_config;
    client_config.client_name = "client";
    client_config.client_version = "1";
    client_config.request_timeout_ms = 1000;
    McpClientBridge client(pair.host_side, client_config);
    require(client.connect_and_discover().ok(), "timeout scenario handshake");
    auto result = client.call_tool("slow", Json::object(), 40);
    require(!result && result.status == NexusStatus::Timeout, "request timeout");
    client.disconnect(); server.stop();
}
void scenario_disconnect_wakes_pending() {
    auto pair = create_in_process_transport_pair(InProcessConfig{32, true});
    std::atomic<bool> in_call{false};
    McpServerBridge server(pair.endpoint_side);
    server.set_tool_handlers(
        [] { return std::vector<ToolDescriptor>{{"hang", "hang", Json::object(), RiskTier::ReadOnly}}; },
        [&in_call](const std::string&, const Json&) {
            in_call.store(true, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            return Result<Json>::success(Json::object());
        });
    require(server.start().ok(), "disconnect server start");
    McpClientConfig client_config;
    client_config.client_name = "client";
    client_config.client_version = "1";
    client_config.request_timeout_ms = 10000;
    McpClientBridge client(pair.host_side, client_config);
    require(client.connect_and_discover().ok(), "disconnect scenario handshake");
    std::mutex mutex; std::condition_variable cv; bool finished = false;
    Result<Json> result;
    std::thread worker([&] { result = client.call_tool("missing", Json::object()); std::lock_guard<std::mutex> lock(mutex); finished = true; cv.notify_all(); });
    while (!in_call.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto start = std::chrono::steady_clock::now();
    std::thread killer([&] { server.stop(); });
    bool woke = false;
    { std::unique_lock<std::mutex> lock(mutex); woke = cv.wait_for(lock, std::chrono::seconds(2), [&] { return finished; }); }
    if (!woke) client.disconnect();
    worker.join();
    killer.join();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    require(woke, "peer disconnect wakes pending request");
    require(!result && (result.status == NexusStatus::Closed || result.status == NexusStatus::TransportError),
            "pending call failed on disconnect");
    require(elapsed < 2000, "disconnect returned before request timeout");
    client.disconnect();
}
}
int main(int argc, char** argv) {
    self_executable = resolve_self_executable(argc > 0 ? argv[0] : nullptr);
    if (argc > 1 && std::string(argv[1]) == "--mcp-server") return run_mock_mcp_server();
    const std::vector<std::pair<const char*, std::function<void()>>> scenarios = {
        {"in-process handshake/tools/resources/notifications (inline + async)", [] {
             scenario_in_process(false);
             scenario_in_process(true);
         }},
        {"subprocess MCP end-to-end", scenario_subprocess},
        {"request timeout", scenario_timeout},
        {"disconnect wakes pending request", scenario_disconnect_wakes_pending},
    };
    std::size_t failed = 0;
    for (const auto& scenario : scenarios) {
        try {
            scenario.second();
            std::cout << "[PASS] " << scenario.first << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAIL] " << scenario.first << ": " << error.what() << '\n';
        }
    }
    std::cout << "=== " << (scenarios.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
