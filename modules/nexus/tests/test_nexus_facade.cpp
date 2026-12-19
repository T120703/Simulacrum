#include "nexus/nexus.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

using namespace simulacrum::nexus;
namespace fs = std::filesystem;

namespace {

std::string self_executable;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string resolve_executable(const char* argv0) {
#if defined(__linux__)
    std::error_code executable_error;
    const auto executable_path = fs::read_symlink("/proc/self/exe", executable_error);
    if (!executable_error && !executable_path.empty()) return executable_path.string();
#endif
    std::error_code absolute_error;
    const auto absolute_path = fs::absolute(argv0 ? argv0 : "", absolute_error);
    return absolute_error ? std::string(argv0 ? argv0 : "") : absolute_path.string();
}

struct TempDir {
    fs::path path = fs::temp_directory_path() /
        ("nexus-facade-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

int run_native_adapter() {
    auto transport = create_stdio_transport();
    std::mutex mutex;
    std::condition_variable cv;
    bool closed = false;
    std::atomic<int> clock_ticks{0};

    EndpointCapabilities caps;
    caps.endpoint_id = "native.dropin";
    caps.roles = {EndpointRole::ToolProvider};
    caps.clock.tick_interval_ms = 40;
    caps.tools.push_back({"ping_echo", "Echo text", Json::object(), RiskTier::ReadOnly});
    caps.tools.push_back({"dangerous", "Privileged action", Json::object(), RiskTier::Privileged});

    transport->set_receive_handler([&](IoEnvelope&& env) {
        if (env.method == methods::kClockUpdate) {
            clock_ticks.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (env.kind != MessageKind::Request || env.method != methods::kToolsCall) return;
        const auto* payload = std::get_if<Json>(&env.payload);
        const Json args = payload && payload->is_object()
            ? payload->value("arguments", Json::object()) : Json::object();
        IoEnvelope response;
        response.id = env.id;
        response.kind = MessageKind::Response;
        response.modality = Modality::Json;
        const std::string name = payload && payload->is_object()
            ? payload->value("name", std::string{}) : std::string{};
        if (name == "ping_echo") {
            response.payload = Json{{"echoed", args.value("msg", std::string{})},
                                   {"clock_ticks", clock_ticks.load()}};
        } else if (name == "dangerous") {
            response.payload = Json{{"ran", true}};
        } else {
            response.error = IoError{-32602, "unknown tool", Json::object()};
        }
        (void)transport->send(std::move(response));
    });
    transport->set_state_handler([&](TransportState state, const std::string&) {
        if (state == TransportState::Closed || state == TransportState::Failed) {
            std::lock_guard<std::mutex> lock(mutex);
            closed = true;
            cv.notify_all();
        }
    });
    if (!transport->open()) return 2;

    IoEnvelope hello;
    hello.id = "hello";
    hello.kind = MessageKind::Request;
    hello.modality = Modality::Json;
    hello.method = methods::kNexusHello;
    hello.payload = capabilities_to_json(caps);
    if (!transport->send(std::move(hello))) return 3;

    std::unique_lock<std::mutex> lock(mutex);
    cv.wait_for(lock, std::chrono::seconds(10), [&] { return closed; });
    transport->close();
    return 0;
}

int run_mcp_adapter() {
    auto transport = create_stdio_transport();
    McpServerConfig config;
    config.server_name = "facade-test-mcp";
    McpServerBridge server(transport, config);
    server.set_tool_handlers(
        [] {
            return std::vector<ToolDescriptor>{
                {"mcp_double", "Double a number", Json::object(), RiskTier::ReadOnly}};
        },
        [](const std::string& name, const Json& args) -> Result<Json> {
            if (name == "mcp_double") {
                return Result<Json>::success(Json{{"doubled", args.value("n", 0) * 2}});
            }
            return Result<Json>::failure(NexusStatus::NotFound, "unknown tool");
        });
    if (!server.start()) return 2;
    while (server.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    server.stop();
    return 0;
}

int run_crash_adapter() {
    if (const char* path = std::getenv("NEXUS_CRASH_COUNT_FILE")) {
        int count = 0;
        std::ifstream input(path);
        input >> count;
        std::ofstream output(path, std::ios::trunc);
        output << count + 1;
    }

    auto transport = create_stdio_transport();
    std::mutex mutex;
    std::condition_variable cv;
    bool acknowledged = false;
    transport->set_receive_handler([&](IoEnvelope&& env) {
        if (env.kind == MessageKind::Response &&
            (env.id == "crash-hello" || env.correlation_id == "crash-hello")) {
            std::lock_guard<std::mutex> lock(mutex);
            acknowledged = true;
            cv.notify_all();
        }
    });
    if (!transport->open()) return 2;
    EndpointCapabilities caps;
    caps.endpoint_id = "crash.dropin";
    IoEnvelope hello;
    hello.id = "crash-hello";
    hello.kind = MessageKind::Request;
    hello.method = methods::kNexusHello;
    hello.payload = capabilities_to_json(caps);
    if (!transport->send(std::move(hello))) return 3;
    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait_for(lock, std::chrono::seconds(3), [&] { return acknowledged; });
    }
    transport->close();
    return 0;
}

void test_in_process_routing_clock_and_cancellation() {
    auto clock = std::make_shared<ManualClock>(1700000000000LL, 0, 0);
    NexusHub hub(clock);
    NexusHubConfig config;
    config.manifest_dir.clear();
    config.start_clock_driver = false;
    require(hub.start(config).ok(), "start hub");

    auto ui_pair = create_in_process_transport_pair({64, false});
    std::vector<IoEnvelope> ui_received;
    ui_pair.endpoint_side->set_receive_handler([&](IoEnvelope&& env) {
        ui_received.push_back(std::move(env));
    });
    require(ui_pair.endpoint_side->open().ok(), "open UI endpoint");
    EndpointCapabilities ui_caps;
    ui_caps.endpoint_id = "tui.chat_cli";
    ui_caps.roles = {EndpointRole::UserIo};
    ui_caps.event_subscriptions = {"chat/*"};
    ui_caps.clock.tick_interval_ms = 250;
    require(hub.attach_in_process(ui_caps, ui_pair.host_side).ok(), "attach UI endpoint");

    auto tool_pair = create_in_process_transport_pair({64, false});
    tool_pair.endpoint_side->set_receive_handler([&](IoEnvelope&& request) {
        if (request.kind != MessageKind::Request || request.method != methods::kToolsCall) return;
        IoEnvelope response;
        response.id = request.id;
        response.kind = MessageKind::Response;
        response.modality = Modality::Json;
        response.payload = Json{{"temp_c", 42.5}};
        (void)tool_pair.endpoint_side->send(std::move(response));
    });
    require(tool_pair.endpoint_side->open().ok(), "open tool endpoint");
    EndpointCapabilities tool_caps;
    tool_caps.endpoint_id = "sensor.thermal";
    tool_caps.roles = {EndpointRole::ToolProvider};
    tool_caps.tools.push_back({"read_temp", "Read temperature", Json::object(), RiskTier::ReadOnly});
    require(hub.attach_in_process(tool_caps, tool_pair.host_side).ok(), "attach tool endpoint");

    std::string received_input;
    hub.subscribe(methods::kChatInput, [&](const IoEnvelope& env) {
        received_input = std::get<std::string>(env.payload);
        IoEnvelope token;
        token.kind = MessageKind::StreamChunk;
        token.modality = Modality::Text;
        token.method = methods::kChatToken;
        token.payload = std::string("hello");
        (void)hub.publish(std::move(token));
    });
    IoEnvelope input;
    input.kind = MessageKind::Notification;
    input.modality = Modality::Text;
    input.method = methods::kChatInput;
    input.payload = std::string("hi");
    require(ui_pair.endpoint_side->send(std::move(input)).ok(), "send chat input");
    require(received_input == "hi", "route chat input to host");
    require(ui_received.size() == 1 && ui_received[0].method == methods::kChatToken,
            "route chat token back to subscribed UI");

    clock->advance_ms(250);
    (void)hub.scheduler().poll_due();
    require(ui_received.size() == 2 && ui_received.back().method == methods::kClockUpdate,
            "deliver endpoint clock subscription");
    const auto result = hub.call_tool("sensor.thermal", "read_temp", Json::object());
    require(result.ok() && result.value["temp_c"] == 42.5, "unified in-process tool call");

    auto abort_signal = hub.register_cancellable("turn-9");
    IoEnvelope cancel;
    cancel.correlation_id = "turn-9";
    cancel.kind = MessageKind::Control;
    cancel.method = methods::kControlCancel;
    require(ui_pair.endpoint_side->send(std::move(cancel)).ok(), "send cancellation");
    require(abort_signal->load(std::memory_order_acquire), "atomically signal cancellation");

    hub.stop();
}

void test_live_attach_unix_socket_auth_and_clock() {
#if defined(_WIN32)
    return;
#else
    TempDir temp;
    const std::string socket_path = (temp.path / "hub.sock").string();
    NexusHub hub;
    NexusHubConfig config;
    config.manifest_dir.clear();
    config.unix_socket_listen_path = socket_path;
    config.auth_token = "test-token";
    config.handshake_timeout_ms = 150;
    require(hub.start(config).ok(), "start Unix live-attach listener");

    auto silent = create_unix_socket_client({socket_path, FramingMode::Ndjson});
    std::mutex silent_mutex;
    std::condition_variable silent_cv;
    bool silent_closed = false;
    silent->set_state_handler([&](TransportState state, const std::string&) {
        if (state == TransportState::Closed || state == TransportState::Failed) {
            std::lock_guard<std::mutex> lock(silent_mutex);
            silent_closed = true;
            silent_cv.notify_all();
        }
    });
    require(silent->open().ok(), "connect client with no hello");
    {
        std::unique_lock<std::mutex> lock(silent_mutex);
        require(silent_cv.wait_for(lock, std::chrono::seconds(2), [&] { return silent_closed; }),
                "close client after handshake timeout");
    }

    auto unauthorized = create_unix_socket_client({socket_path, FramingMode::Ndjson});
    std::mutex unauthorized_mutex;
    std::condition_variable unauthorized_cv;
    bool unauthorized_rejected = false;
    unauthorized->set_receive_handler([&](IoEnvelope&& env) {
        if (env.is_error()) {
            std::lock_guard<std::mutex> lock(unauthorized_mutex);
            unauthorized_rejected = true;
            unauthorized_cv.notify_all();
        }
    });
    require(unauthorized->open().ok(), "connect unauthorized live-attach client");
    EndpointCapabilities rogue_caps;
    rogue_caps.endpoint_id = "rogue.client";
    rogue_caps.auth_token = "wrong-token";
    IoEnvelope rogue_hello;
    rogue_hello.id = "rogue-hello";
    rogue_hello.kind = MessageKind::Request;
    rogue_hello.method = methods::kNexusHello;
    rogue_hello.payload = capabilities_to_json(rogue_caps);
    require(unauthorized->send(std::move(rogue_hello)).ok(), "send invalid auth token");
    {
        std::unique_lock<std::mutex> lock(unauthorized_mutex);
        require(unauthorized_cv.wait_for(lock, std::chrono::seconds(2), [&] {
            return unauthorized_rejected;
        }), "reject unauthorized live-attach client");
    }
    require(!hub.get_endpoint("rogue.client"), "do not register unauthorized endpoint");
    unauthorized->close();

    auto client = create_unix_socket_client({socket_path, FramingMode::Ndjson});
    std::mutex mutex;
    std::condition_variable cv;
    bool accepted = false;
    bool got_token = false;
    int clock_count = 0;
    client->set_receive_handler([&](IoEnvelope&& env) {
        std::lock_guard<std::mutex> lock(mutex);
        if (env.kind == MessageKind::Response && env.id == "hello-1") {
            const auto* payload = std::get_if<Json>(&env.payload);
            accepted = payload && payload->value("accepted", false);
        } else if (env.method == methods::kChatToken) {
            got_token = true;
        } else if (env.method == methods::kClockUpdate) {
            ++clock_count;
        }
        cv.notify_all();
    });
    require(client->open().ok(), "connect live-attach client");
    EndpointCapabilities caps;
    caps.endpoint_id = "live.gui";
    caps.auth_token = "test-token";
    caps.roles = {EndpointRole::UserIo};
    caps.event_subscriptions = {"chat/*"};
    caps.clock.tick_interval_ms = 30;
    IoEnvelope hello;
    hello.id = "hello-1";
    hello.kind = MessageKind::Request;
    hello.method = methods::kNexusHello;
    hello.payload = capabilities_to_json(caps);
    require(client->send(std::move(hello)).ok(), "send live-attach hello");
    {
        std::unique_lock<std::mutex> lock(mutex);
        require(cv.wait_for(lock, std::chrono::seconds(2), [&] { return accepted; }),
                "authenticated live-attach accepted");
    }
    require(hub.get_endpoint("live.gui").has_value(), "register live endpoint");
    IoEnvelope token;
    token.kind = MessageKind::StreamChunk;
    token.method = methods::kChatToken;
    token.payload = std::string("live");
    require(hub.publish(std::move(token)).ok(), "publish token");
    {
        std::unique_lock<std::mutex> lock(mutex);
        require(cv.wait_for(lock, std::chrono::seconds(2), [&] {
            return got_token && clock_count >= 2;
        }), "receive routed token and clock updates");
    }
    client->close();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (hub.get_endpoint("live.gui") && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(!hub.get_endpoint("live.gui"), "detach endpoint after peer disconnect");
    hub.stop();
#endif
}

void test_drop_in_manifest_hot_reload_native_and_mcp() {
    const auto parsed_config = parse_nexus_config(
        R"({"nexus":{"manifest_dir":"test.d","manifest_scan_interval_ms":0,"auth_token":"secret"}})");
    require(parsed_config.ok() && parsed_config.value.manifest_dir == "test.d" &&
            parsed_config.value.auth_token == "secret", "parse nested nexus config");
    const auto parsed_manifest = parse_endpoint_manifest(
        R"({"id":"sample","protocol":"mcp","transport":{"type":"subprocess_stdio","command":"adapter","args":["--mode"],"framing":"ndjson"},"max_risk_tier":"read_only","allowed_methods":["chat/*"],"root_uris":["file:///workspace"]})");
    require(parsed_manifest.ok() && parsed_manifest.value.protocol == AdapterProtocol::Mcp &&
            parsed_manifest.value.command == "adapter" &&
            parsed_manifest.value.allowed_methods.size() == 1 &&
            parsed_manifest.value.root_uris.size() == 1, "parse endpoint manifest fields");
    const auto unix_manifest = parse_endpoint_manifest(
        R"({"id":"unix.adapter","transport":{"type":"unix","socket_path":"/tmp/nexus.sock"}})");
    require(unix_manifest.ok() &&
            unix_manifest.value.transport == ManifestTransportKind::UnixSocketClient,
            "accept unix transport alias");
    const auto disabled_manifest = parse_endpoint_manifest(
        R"({"id":"disabled.adapter","enabled":false})");
    require(disabled_manifest.ok() && !disabled_manifest.value.enabled,
            "allow disabled manifest without transport configuration");

    TempDir temp;
    const auto manifest_dir = temp.path / "nexus.d";
    fs::create_directories(manifest_dir);
    NexusHub hub;
    NexusHubConfig config;
    config.manifest_dir = manifest_dir.string();
    config.manifest_scan_interval_ms = 0;
    config.handshake_timeout_ms = 3000;
    require(hub.start(config).ok(), "start hub with empty manifest directory");

    {
        std::ofstream manifest(manifest_dir / "native.json");
        manifest << Json{
            {"id", "native.dropin"}, {"protocol", "nexus-jsonrpc"},
            {"transport", {{"type", "subprocess_stdio"}, {"command", self_executable},
                            {"args", Json::array({"--native-adapter"})}, {"framing", "ndjson"}}},
            {"auto_restart", false}, {"max_risk_tier", "read_only"}
        }.dump(2);
    }
    const auto first = hub.reload_manifests();
    require(first.ok() && first.value == 1, "discover native manifest");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    const auto echo = hub.call_tool("native.dropin", "ping_echo", Json{{"msg", "zero-rebuild"}});
    require(echo.ok() && echo.value["echoed"] == "zero-rebuild", "call native manifest tool");
    require(echo.value["clock_ticks"].get<int>() > 0, "route clock events to native adapter");
    const auto discovered_tools = hub.list_all_tools();
    const auto privileged = std::find_if(discovered_tools.begin(), discovered_tools.end(),
        [](const QualifiedTool& item) { return item.tool.name == "dangerous"; });
    require(privileged != discovered_tools.end() &&
            privileged->tool.risk_tier == RiskTier::Privileged,
            "do not relabel an over-tier tool as read-only");
    require(!hub.call_tool("native.dropin", "dangerous", Json::object()),
            "enforce manifest max_risk_tier before tool dispatch");
    require(hub.get_endpoint("native.dropin").has_value(), "native endpoint remains attached after tool calls");

    const auto crash_count_path = temp.path / "crash-count.txt";
    {
        std::ofstream manifest(manifest_dir / "crash.json");
        manifest << Json{
            {"id", "crash.dropin"}, {"protocol", "nexus-jsonrpc"},
            {"transport", {{"type", "subprocess_stdio"}, {"command", self_executable},
                            {"args", Json::array({"--crash-adapter"})},
                            {"env", {{"NEXUS_CRASH_COUNT_FILE", crash_count_path.string()}}}}},
            {"auto_restart", true}, {"restart_backoff_ms", 350}, {"max_restarts", 1}
        }.dump(2);
    }
    const auto crash_attach = hub.reload_manifests();
    require(crash_attach.ok() && crash_attach.value == 1,
            "attach crash-loop test adapter: " + crash_attach.error_message +
            " (changes=" + std::to_string(crash_attach.value) + ")");
    const auto read_crash_count = [&] {
        int count = 0;
        std::ifstream input(crash_count_path);
        input >> count;
        return count;
    };
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (read_crash_count() < 1 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(read_crash_count() == 1, "first crash adapter launch recorded");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    require(read_crash_count() == 1, "restart honors configured backoff");
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (read_crash_count() < 2 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(read_crash_count() == 2, "crashed adapter restarted once after backoff");
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
    require(read_crash_count() == 2, "max_restarts prevents further respawns");

    const auto disabled_count_path = temp.path / "disabled-crash-count.txt";
    {
        std::ofstream manifest(manifest_dir / "disabled-crash.json");
        manifest << Json{
            {"id", "disabled-crash.dropin"}, {"protocol", "nexus-jsonrpc"},
            {"transport", {{"type", "subprocess_stdio"}, {"command", self_executable},
                            {"args", Json::array({"--crash-adapter"})},
                            {"env", {{"NEXUS_CRASH_COUNT_FILE", disabled_count_path.string()}}}}},
            {"auto_restart", false}, {"max_restarts", 0}
        }.dump(2);
    }
    const auto disabled_attach = hub.reload_manifests();
    require(disabled_attach.ok() && disabled_attach.value == 1,
            "attach adapter with auto_restart disabled");
    const auto read_disabled_count = [&] {
        int count = 0;
        std::ifstream input(disabled_count_path);
        input >> count;
        return count;
    };
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (read_disabled_count() < 1 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    int disabled_launches = read_disabled_count();
    require(disabled_launches == 1, "auto_restart=false launches only once");
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (hub.get_endpoint("disabled-crash.dropin") && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    require(!hub.get_endpoint("disabled-crash.dropin"), "auto_restart=false crash detaches endpoint");
    const auto unchanged_reload = hub.reload_manifests();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    disabled_launches = read_disabled_count();
    require(unchanged_reload.ok() && unchanged_reload.value == 0 && disabled_launches == 1,
            "unchanged auto_restart=false manifest does not respawn crashed adapter");

    const auto mcp_path = manifest_dir / "mcp.json";
    {
        std::ofstream manifest(mcp_path);
        manifest << Json{
            {"id", "mcp.dropin"}, {"protocol", "mcp"},
            {"transport", {{"type", "subprocess_stdio"}, {"command", self_executable},
                            {"args", Json::array({"--mcp-adapter"})}, {"framing", "ndjson"}}},
            {"auto_restart", false}
        }.dump(2);
    }
    const auto second = hub.reload_manifests();
    require(second.ok() && second.value == 1, "hot-reload MCP manifest without restarting native");
    require(hub.list_all_tools().size() == 3, "unify native and MCP discovery");
    const auto doubled = hub.call_tool("mcp.dropin", "mcp_double", Json{{"n", 21}});
    require(doubled.ok() && doubled.value["content"][0]["text"].get<std::string>().find("42") != std::string::npos,
            "call MCP tool through unified API");

    fs::remove(mcp_path);
    const auto third = hub.reload_manifests();
    require(third.ok() && third.value == 1, "remove MCP adapter by manifest hot-reload");
    require(!hub.get_endpoint("mcp.dropin") && hub.get_endpoint("native.dropin"),
            "detach only removed manifest");
    hub.stop();
    require(hub.stats().active_timers == 0, "stop releases hub timers");
}

void test_policy_hook_blocks_unauthorized_method() {
    NexusHub hub(std::make_shared<ManualClock>(0, 0, 0));
    NexusHubConfig config;
    config.manifest_dir.clear();
    config.start_clock_driver = false;
    require(hub.start(config).ok(), "start hub for policy test");
    hub.set_policy_hook([](const EndpointCapabilities&, const IoEnvelope& env) {
        return env.method == "admin/wipe"
            ? PolicyDecision{false, false, "wipe forbidden"}
            : PolicyDecision{};
    });
    bool observed = false;
    hub.subscribe("admin/*", [&](const IoEnvelope&) { observed = true; });

    auto pair = create_in_process_transport_pair({16, false});
    bool rejected = false;
    pair.endpoint_side->set_receive_handler([&](IoEnvelope&& env) {
        if (env.is_error() && env.error->code == -32003) rejected = true;
    });
    require(pair.endpoint_side->open().ok(), "open policy-test peer");
    EndpointCapabilities caps;
    caps.endpoint_id = "untrusted";
    require(hub.attach_in_process(caps, pair.host_side).ok(), "attach policy-test peer");
    IoEnvelope request;
    request.id = "policy-1";
    request.kind = MessageKind::Request;
    request.method = "admin/wipe";
    require(pair.endpoint_side->send(std::move(request)).ok(), "send restricted method");
    require(!observed && rejected, "deny method before host routing and return JSON-RPC error");
    require(hub.stats().messages_dropped > 0, "count denied message");
    hub.stop();
}

} // namespace

int main(int argc, char** argv) {
    self_executable = resolve_executable(argc > 0 ? argv[0] : nullptr);
    if (argc > 1 && std::string(argv[1]) == "--native-adapter") return run_native_adapter();
    if (argc > 1 && std::string(argv[1]) == "--mcp-adapter") return run_mcp_adapter();
    if (argc > 1 && std::string(argv[1]) == "--crash-adapter") return run_crash_adapter();

    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"InProcess routing, clock and cancellation", test_in_process_routing_clock_and_cancellation},
        {"UnixSocket live-attach auth, routing and clock", test_live_attach_unix_socket_auth_and_clock},
        {"Manifest hot-reload with native and MCP adapters", test_drop_in_manifest_hot_reload_native_and_mcp},
        {"PolicyHook security gate", test_policy_hook_blocks_unauthorized_method},
    };
    size_t failed = 0;
    for (const auto& scenario : suite) {
        try {
            scenario.second();
            std::cout << "[PASS] " << scenario.first << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "[FAIL] " << scenario.first << ": " << error.what() << '\n';
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
